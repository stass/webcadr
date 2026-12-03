/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The allocator (docs/allocator-contract.md). The memory image is
 * synthetic, laid out as the contract's worked examples (section 14) are;
 * the tests named after an example check it. Every page the tests use is
 * resident: the pager's touch is pager_stub.c's raw read.
 *
 * Areas: 024 the extra PDL (region 024 at 132400, length 45400, free
 * pointer 37234), 040 the default area (region 041 at 2000000, NEW LIST,
 * free pointer 776), 056 the background area (region 055 NEW STRUCTURE at
 * 4000000, then region 056 COPY STRUCTURE at 4740000, free pointer 6455).
 * The frame: ap = 700000, sp = 700010; NIL is SYMBOL 400000, T SYMBOL
 * 400005. The running FEF is at 200000, its code from PC 60.
 */

#include <stddef.h>
#include <string.h>

#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/pager.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES 64u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        0700000u
#define SP        0700010u
#define CELL      0500001u /* a symbol's value cell */

#define NIL_WORD  lm_q_make(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD    lm_q_make(0, LM_DTP_SYMBOL, 0400005u)

enum { D_IGNORE };
enum { CONS_AREA = 040, WS_AREA = 056, EXTRA = 024 };
enum { M_MAKE_POINTER = 200, M_RPLACD = 216, M_NCONS = 244, M_NCONS_IN_AREA,
    M_CONS, M_CONS_IN_AREA, M_XCONS, M_XCONS_IN_AREA, M_MAKE_LIST = 285,
    M_LIST, M_GC_CONS_WORK = 342, M_GC_SCAV_RESET = 357, M_AAI = 397, M_AAIA,
    M_MAKE_POINTER_OFFSET, M_MAKE_REGION = 436 };

static lm_t vm;
static insn_t ins;
static uint32_t next_frame;

static lm_q_t
fix(uint32_t v)
{
	return lm_q_make(0, LM_DTP_FIX, v & LM_Q_POINTER_MASK);
}

static lm_q_t
ext(uint32_t p)
{
	return lm_q_make(0, LM_DTP_EXTENDED_NUMBER, p);
}

static lm_q_t
end(uint32_t area)
{
	return fix(LM_Q_BOXED_SIGN_BIT_MASK | area);
}

static lm_q_t
bits(uint32_t space, uint32_t rep, bool extra_pdl)
{
	return fix((space << LM_REGION_SPACE_TYPE_POS) |
	    (rep << LM_REGION_REPRESENTATION_TYPE_POS) |
	    (1u << LM_REGION_OLDSPACE_META_BIT_POS) |
	    (extra_pdl ? 0 : 1u << LM_REGION_EXTRA_PDL_META_BIT_POS));
}

static lm_q_t
flonum_header(void)
{
	return lm_q_make(0, LM_DTP_HEADER,
	    LM_HEADER_TYPE_FLONUM << LM_HEADER_TYPE_FIELD_POS);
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
map(uint32_t page, uint32_t flags)
{
	LM_CHECK(test_pht_map(page, next_frame++, LM_XLATE_READ_WRITE, flags));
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
	return peek(LM_AREA_ORIGIN_REGION_FREE_POINTER + r);
}

/* Maps every page the tests use, but the one at address `unmapped`. */
static void
setup_without(uint32_t unmapped)
{
	static const uint32_t pages[] = {
		0400, LM_AREA_ORIGIN_REGION_ORIGIN, LM_AREA_ORIGIN_REGION_LENGTH,
		LM_AREA_ORIGIN_REGION_BITS, LM_AREA_ORIGIN_REGION_FREE_POINTER,
		LM_AREA_ORIGIN_ADDRESS_SPACE_MAP,
		LM_AREA_ORIGIN_REGION_GC_POINTER,
		LM_AREA_ORIGIN_REGION_LIST_THREAD,
		LM_AREA_ORIGIN_AREA_REGION_LIST, LM_AREA_ORIGIN_AREA_REGION_BITS,
		LM_AREA_ORIGIN_AREA_REGION_SIZE,
		LM_AREA_ORIGIN_AREA_MAXIMUM_SIZE, FEF_AT, FEF_AT + 0400,
		AP - 0400, AP, CELL, 02000400, 02001000, 04746400, 04000000,
		01100000,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	next_frame = 0;
	for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
		if (pages[i] != unmapped)
			map(pages[i] >> LM_PAGE_BITS, 0);
	}
	map(0132400 >> LM_PAGE_BITS, LM_XLATE_EXTRA_PDL);
	map(0171400 >> LM_PAGE_BITS, LM_XLATE_EXTRA_PDL);

	poke(FEF_AT + LM_FEFHI_IPC, lm_q_make(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(AP - 1, fix(3));
	poke(AP, lm_q_make(0, LM_DTP_FEF_POINTER, FEF_AT));

	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + EXTRA, fix(EXTRA));
	region(EXTRA, 0132400, 045400,
	    bits(LM_REGION_SPACE_EXTRA_PDL, 1, true), 037234, end(EXTRA));
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + CONS_AREA, fix(041));
	region(041, 02000000, 0100000, bits(LM_REGION_SPACE_NEW, 0, false),
	    0776, end(CONS_AREA));
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + WS_AREA, fix(055));
	region(055, 04000000, 0400000, bits(LM_REGION_SPACE_NEW, 1, false), 0,
	    fix(056));
	region(056, 04740000, 01000000, bits(LM_REGION_SPACE_COPY, 1, false),
	    06455, end(WS_AREA));

	vm = (lm_t){
		.state = {
			.fef = lm_q_make(0, LM_DTP_FEF_POINTER, FEF_AT),
			.pc = CODE_PC, .ap = AP, .ipmark = AP, .sp = SP,
			.t = fix(1),
			.scons_cache = { fix(EXTRA), EXTRA, fix(0171634),
			    fix(0172000), 0132400 },
			.lcons_cache = { fix(CONS_AREA), 041, fix(02000776),
			    fix(02001000), 02000000 },
		},
		.pdl_origin = AP - 0100, .pdl_limit = AP + 0377,
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	/* The paging partition bounds a new region (allocator contract 4). */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = 0, .pages = 0100000 });
	vm.a_memory[042] = fix(CONS_AREA);
	vm.a_memory[064] = T_WORD;
	vm.a_memory[0133] = fix(WS_AREA);
	vm.a_memory[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS] = fix(077000000);
	ins = (insn_t){ .fef = vm.state.fef, .pc = CODE_PC, .row = "test" };
}

static void
setup(void)
{
	setup_without(0);
}

static uint16_t
misc(unsigned number)
{
	return (uint16_t)((D_IGNORE << 14) | (13u << 9) | number);
}

/* Runs misc instruction `number` on args[0..n-1], the last at sp. */
static lm_run_t
run_misc(unsigned number, const lm_q_t *args, size_t n)
{
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), args[i]);
	poke(FEF_AT + CODE_PC / 2, misc(number));
	return lm_run(&vm, 1);
}

static bool
trapped(const char *name)
{
	return vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    same(vm.state.stop.trap, name);
}

/* A flonum at p: its header and one word of bits. */
static void
flonum_at(lm_vaddr_t p)
{
	poke(p, flonum_header());
	poke(p + 1, 012345u);
}

LM_TEST(alloc_worked_example_flonum_takes_the_structure_cache)
{
	lm_vaddr_t a = 0;

	setup();
	LM_CHECK(lm_t0_alloc(&vm, &ins, ALLOC_STRUCTURE, fix(EXTRA), 2, false,
	    NULL, &a));
	LM_CHECK(a == 0171634);
	LM_CHECK(vm.state.scons_cache[2] == fix(0171636));
	LM_CHECK(vm.a_memory[0166] == 010);
	LM_CHECK(free_pointer(EXTRA) == fix(037236));
}

LM_TEST(alloc_worked_example_flonum_stored_is_copied_out)
{
	setup();
	flonum_at(0171634);
	poke(CELL, lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 0));
	vm.state.lcons_cache[1] = 056; /* a cache naming the copy region */
	LM_CHECK(lm_t0_write_typed(&vm, &ins, CELL, LM_KIND_TRANSPORT_WRITE,
	    ext(0171634), "test"));
	LM_CHECK(free_pointer(056) == fix(06457));
	LM_CHECK(peek(04746455) == flonum_header() && peek(04746456) == 012345u);
	LM_CHECK(peek(0171634) == lm_q_make(LM_CDR_ERROR, LM_DTP_HEADER_FORWARD,
	    04746455));
	LM_CHECK(peek(0171635) == lm_q_make(LM_CDR_ERROR, LM_DTP_HEADER_FORWARD,
	    04746456));
	LM_CHECK(peek(CELL) == lm_q_make(LM_CDR_NEXT, LM_DTP_EXTENDED_NUMBER,
	    04746455));
	LM_CHECK(vm.a_memory[0166] == 0);
	LM_CHECK(vm.state.lcons_cache[0] == 0);
	LM_CHECK(vm.state.scons_cache[0] == fix(EXTRA));

	/* The same pointer stored twice: the forward, no allocation. */
	LM_CHECK(lm_t0_write_tested(&vm, &ins, CELL + 1, ext(0171634), "test"));
	LM_CHECK(peek(CELL + 1) == ext(04746455));
	LM_CHECK(free_pointer(056) == fix(06457));
}

LM_TEST(alloc_worked_example_cons_of_a_flonum_copies_the_car)
{
	const lm_q_t args[] = { ext(0171634), NIL_WORD };

	setup();
	flonum_at(0171634);
	LM_CHECK(run_misc(M_CONS, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_LIST, 02000776));
	LM_CHECK(peek(02000777) == lm_q_make(LM_CDR_ERROR, LM_DTP_SYMBOL,
	    0400000));
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_EXTENDED_NUMBER, 04746455));
	LM_CHECK(vm.state.sp == SP - 2 && free_pointer(041) == fix(01000));
	LM_CHECK(vm.state.lcons_cache[2] == fix(02001000));
}

LM_TEST(alloc_worked_example_make_list_walks_and_refills_the_cache)
{
	const lm_q_t args[] = { fix(0), NIL_WORD, fix(3) };

	setup();
	vm.state.lcons_cache[2] = fix(02000776);
	LM_CHECK(run_misc(M_MAKE_LIST, args, 3) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_LIST, 02000776));
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 0));
	LM_CHECK(peek(02000777) == lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 0));
	LM_CHECK(peek(02001000) == lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 0));
	LM_CHECK(free_pointer(041) == fix(01001));
	LM_CHECK(vm.state.lcons_cache[0] == fix(CONS_AREA) &&
	    vm.state.lcons_cache[1] == 041 &&
	    vm.state.lcons_cache[2] == fix(02001001) &&
	    vm.state.lcons_cache[3] == fix(02001400) &&
	    vm.state.lcons_cache[4] == 02000000);
	LM_CHECK(vm.state.sp == SP - 3 && vm.a_memory[0166] == 014);
}

LM_TEST(alloc_touches_the_next_page_at_the_same_offset)
{
	const lm_q_t args[] = { fix(0), NIL_WORD, fix(3) };

	setup_without(02001000);
	/* Without the pager's hook the funnel stops on the unmapped page. */
	lm_mem_set_pager(NULL);
	LM_CHECK(run_misc(M_MAKE_LIST, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.address == 02001376);
	LM_CHECK(free_pointer(041) == fix(0776));
	LM_CHECK(vm.state.lcons_cache[2] == fix(02000776));
}

LM_TEST(alloc_refusals_trap_or_stop)
{
	lm_vaddr_t a;
	const lm_q_t bad_area[] = { fix(1), fix(2),
	    lm_q_make(0, LM_DTP_LIST, 0) };
	const lm_q_t high_area[] = { fix(1), fix(2), fix(0400) };
	const lm_q_t negative[] = { fix(0), NIL_WORD, fix(LM_Q_POINTER_MASK) };
	const lm_q_t not_fix[] = { fix(0), NIL_WORD, NIL_WORD };

	setup();
	LM_CHECK(!lm_t0_alloc(&vm, &ins, ALLOC_LIST, NIL_WORD, 0, false, NULL,
	    &a) && trapped("CONS-ZERO-SIZE M-B"));
	setup();
	LM_CHECK(run_misc(M_CONS_IN_AREA, bad_area, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP AREA M-S NIL CONS-GET-AREA"));
	LM_CHECK(vm.state.sp == SP - 1);
	setup();
	LM_CHECK(run_misc(M_CONS_IN_AREA, high_area, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap == NULL &&
	    vm.state.stop.address == fix(0400));
	setup();
	LM_CHECK(run_misc(M_MAKE_LIST, negative, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP NONNEGATIVE-FIXNUM PP 2 XNMKLS"));
	LM_CHECK(vm.state.sp == SP);
	setup();
	LM_CHECK(run_misc(M_MAKE_LIST, not_fix, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP FIXNUM PP 2 XNMKLS") && vm.state.sp == SP);
}

LM_TEST(alloc_decodes_a_symbol_area_spec_through_its_value)
{
	const lm_q_t args[] = { fix(1), fix(2),
	    lm_q_make(0, LM_DTP_SYMBOL, CELL - 1) };

	setup();
	poke(CELL, fix(CONS_AREA));
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_LIST, 02000776));
	LM_CHECK(vm.state.lcons_cache[0] == fix(CONS_AREA));
	LM_CHECK(vm.state.lcons_cache[3] == fix(02001000));
}

LM_TEST(alloc_walk_halts_on_free_and_stops_on_a_cycle)
{
	lm_vaddr_t a;

	setup();
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + 070, fix(070));
	region(070, 03000000, 0400, bits(LM_REGION_SPACE_FREE, 0, false), 0,
	    end(070));
	LM_CHECK(!lm_t0_alloc(&vm, &ins, ALLOC_LIST, fix(070), 2, false, NULL,
	    &a) && vm.state.stop.reason == LM_STOP_HALT);
	setup();
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + 071, fix(071));
	region(071, 03000000, 0400, bits(LM_REGION_SPACE_STATIC, 0, false),
	    0400, fix(071));
	LM_CHECK(!lm_t0_alloc(&vm, &ins, ALLOC_LIST, fix(071), 2, false, NULL,
	    &a) && vm.state.stop.reason == LM_STOP_FAULT);
	LM_CHECK(vm.state.stop.operands[0] == fix(071));
	setup();
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + 071, fix(0400));
	LM_CHECK(!lm_t0_alloc(&vm, &ins, ALLOC_LIST, fix(071), 2, false, NULL,
	    &a) && vm.state.stop.reason == LM_STOP_FAULT);
}

/* Area 072: one full NEW LIST region 072; free regions 0100, 0101. */
static void
full_area(uint32_t maximum, uint32_t area_bits)
{
	setup();
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + 072, fix(072));
	region(072, 03000000, 040000, bits(LM_REGION_SPACE_NEW, 0, false),
	    040000, end(072));
	poke(LM_AREA_ORIGIN_AREA_REGION_SIZE + 072, fix(040000));
	poke(LM_AREA_ORIGIN_AREA_MAXIMUM_SIZE + 072, fix(maximum));
	poke(LM_AREA_ORIGIN_AREA_REGION_BITS + 072, fix(area_bits));
	poke(0400 + LM_SYS_COM_FREE_REGION_NUM_LIST, fix(0100));
	poke(LM_AREA_ORIGIN_REGION_LIST_THREAD + 0100, fix(0101));
}

LM_TEST(alloc_makes_a_new_region_and_links_it_first)
{
	const lm_q_t args[] = { fix(1), fix(2), fix(072) };
	lm_q_t b = (LM_REGION_SPACE_NEW << LM_REGION_SPACE_TYPE_POS) |
	    (1u << LM_REGION_OLDSPACE_META_BIT_POS);

	full_area(037777777, LM_REGION_SPACE_NEW << LM_REGION_SPACE_TYPE_POS);
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_LIST, 01100000));
	LM_CHECK(peek(LM_AREA_ORIGIN_AREA_REGION_LIST + 072) == fix(0100));
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_LIST_THREAD + 0100) == fix(072));
	LM_CHECK(peek(0400 + LM_SYS_COM_FREE_REGION_NUM_LIST) == fix(0101));
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_ORIGIN + 0100) == fix(01100000));
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_LENGTH + 0100) == fix(040000));
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_BITS + 0100) == fix(b));
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_GC_POINTER + 0100) == fix(0));
	LM_CHECK(free_pointer(0100) == fix(2));
	LM_CHECK(peek(LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + 4) == 0100u << 16);
	LM_CHECK(vm.a_memory[071] == 1 && vm.a_memory[072] == 0100);
	LM_CHECK(vm.state.lcons_cache[0] == fix(072) &&
	    vm.state.lcons_cache[1] == 0100 &&
	    vm.state.lcons_cache[2] == fix(01100002) &&
	    vm.state.lcons_cache[3] == fix(01100400));
}

LM_TEST(alloc_new_region_refusals)
{
	const lm_q_t args[] = { fix(1), fix(2), fix(072) };
	const uint32_t new = LM_REGION_SPACE_NEW << LM_REGION_SPACE_TYPE_POS;

	full_area(040001, new);
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("AREA-OVERFLOW M-S") && vm.state.sp == SP - 1);
	full_area(037777777, LM_REGION_SPACE_FIXED << LM_REGION_SPACE_TYPE_POS);
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("RCONS-FIXED"));
	full_area(037777777, LM_REGION_SPACE_OLD << LM_REGION_SPACE_TYPE_POS);
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_HALT);
	full_area(037777777, new);
	/* The pager's partition sets the limit: here the dynamic origin. */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .pages = 022 * 0100 });
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("VIRTUAL-MEMORY-OVERFLOW"));
	full_area(037777777, new);
	poke(0400 + LM_SYS_COM_FREE_REGION_NUM_LIST, fix(0));
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("REGION-TABLE-OVERFLOW"));
	full_area(037777777, new);
	lm_pager_attach(&vm, NULL);
	LM_CHECK(run_misc(M_CONS_IN_AREA, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap == NULL);
}

LM_TEST(alloc_make_region_row_links_nothing)
{
	const lm_q_t args[] = { fix(1u << LM_REGION_OLDSPACE_META_BIT_POS),
	    fix(1) };
	const lm_q_t zero[] = { fix(0), fix(0) };

	full_area(037777777, 0);
	LM_CHECK(run_misc(M_MAKE_REGION, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(0100) && vm.state.sp == SP - 2);
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_LENGTH + 0100) == fix(040000));
	LM_CHECK(peek(LM_AREA_ORIGIN_AREA_REGION_LIST + 072) == fix(072));
	full_area(037777777, 0);
	LM_CHECK(run_misc(M_MAKE_REGION, zero, 2) == LM_STOP_UNIMPLEMENTED);
}

LM_TEST(alloc_extra_pdl_overflow_purges_and_resets)
{
	lm_vaddr_t a = 0;
	lm_q_t root = ext(0132400);
	alloc_roots_t roots = { 0 };

	setup();
	flonum_at(0132400);
	poke(LM_AREA_ORIGIN_REGION_FREE_POINTER + EXTRA, fix(045400));
	vm.state.scons_cache[0] = 0;
	poke(SP, ext(0132400));
	roots.reg[ROOT_M_Q] = &root;
	LM_CHECK(lm_t0_alloc(&vm, &ins, ALLOC_STRUCTURE, fix(EXTRA), 2, false,
	    &roots, &a));
	LM_CHECK(root == ext(04746455) && peek(SP) == ext(04746455));
	LM_CHECK(peek(0400 + LM_SYS_COM_TEMPORARY) == ext(04746455));
	LM_CHECK(a == 0132400 && free_pointer(EXTRA) == fix(2));
	LM_CHECK(free_pointer(056) == fix(06457));
}

LM_TEST(alloc_extra_pdl_overflow_too_large_goes_to_the_default_area)
{
	lm_vaddr_t a = 0;

	setup();
	poke(LM_AREA_ORIGIN_REGION_LENGTH + EXTRA, fix(010));
	vm.state.scons_cache[0] = 0;
	vm.a_memory[042] = fix(WS_AREA);
	LM_CHECK(lm_t0_alloc(&vm, &ins, ALLOC_STRUCTURE, fix(EXTRA), 011, false,
	    NULL, &a));
	LM_CHECK(a == 04000000 && free_pointer(055) == fix(011));
	LM_CHECK(vm.state.scons_cache[0] == fix(WS_AREA));
}

LM_TEST(alloc_uncons_gives_back_the_last_block_or_writes_a_header)
{
	lm_vaddr_t a = 0;

	setup();
	poke(LM_AREA_ORIGIN_REGION_GC_POINTER + EXTRA, fix(0200000));
	LM_CHECK(lm_t0_alloc(&vm, &ins, ALLOC_STRUCTURE, fix(EXTRA), 2, false,
	    NULL, &a));
	LM_CHECK(lm_t0_alloc_uncons(&vm, &ins, a, 2));
	LM_CHECK(free_pointer(EXTRA) == fix(037234));
	LM_CHECK(vm.state.scons_cache[2] == fix(0171634));
	LM_CHECK(vm.a_memory[0166] == 6);
	LM_CHECK(peek(LM_AREA_ORIGIN_REGION_GC_POINTER + EXTRA) ==
	    fix(0171636));
	LM_CHECK(lm_t0_alloc_uncons(&vm, &ins, 0171600, 3));
	LM_CHECK(peek(0171600) == lm_q_make(0, LM_DTP_ARRAY_HEADER,
	    (LM_ART_32B << LM_ARRAY_TYPE_FIELD_POS) |
	    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS) | 2u));
	LM_CHECK(free_pointer(EXTRA) == fix(037234));
	LM_CHECK(!lm_t0_alloc_uncons(&vm, &ins, 0171600, 02001) &&
	    vm.state.stop.reason == LM_STOP_HALT);
}

LM_TEST(alloc_copy_of_a_rational_tests_its_boxed_words)
{
	setup();
	poke(0171640, lm_q_make(0, LM_DTP_HEADER,
	    LM_HEADER_TYPE_RATIONAL << LM_HEADER_TYPE_FIELD_POS));
	poke(0171641, ext(0171650));
	poke(0171642, fix(3));
	flonum_at(0171650);
	LM_CHECK(lm_t0_write_tested(&vm, &ins, CELL, ext(0171640), "test"));
	LM_CHECK(peek(CELL) == ext(04746455));
	LM_CHECK(peek(04746456) == ext(04746460));
	LM_CHECK(peek(04746460) == flonum_header());
	LM_CHECK(free_pointer(056) == fix(06462) && vm.state.sp == SP);
	LM_CHECK(peek(SP + 1) == ext(04746455));
}

LM_TEST(alloc_write_test_exemptions_and_refusals)
{
	setup();
	flonum_at(0171634);
	/* Rule 2: a store into the extra PDL; rule 3: a store into the PDL. */
	LM_CHECK(lm_t0_write_tested(&vm, &ins, 0171700, ext(0171634), "t"));
	LM_CHECK(lm_t0_write_tested(&vm, &ins, SP, ext(0171634), "t"));
	LM_CHECK(peek(SP) == ext(0171634) && free_pointer(056) == fix(06455));
	/* The stack group's clean: no PDL exemption. */
	LM_CHECK(lm_t0_alloc_clean_pdl(&vm, &ins, vm.pdl_origin, SP));
	/* pdl_limit is the first address past the PDL. */
	LM_CHECK(!lm_t0_alloc_clean_pdl(&vm, &ins, vm.pdl_limit, vm.pdl_limit));
	LM_CHECK(vm.state.stop.reason == LM_STOP_FAULT);
	LM_CHECK(peek(SP) == ext(04746455));
	/* U2: a locative into the extra PDL stops, the word stored. */
	LM_CHECK(!lm_t0_write_tested(&vm, &ins, CELL,
	    lm_q_make(0, LM_DTP_LOCATIVE, 0171700), "t"));
	LM_CHECK(vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.address == lm_q_make(0, LM_DTP_LOCATIVE,
	    0171700));
}

LM_TEST(alloc_xcons_and_ncons_rows)
{
	const lm_q_t x[] = { fix(5), fix(7), fix(CONS_AREA) };
	const lm_q_t n[] = { fix(5) };

	setup();
	LM_CHECK(run_misc(M_XCONS_IN_AREA, x, 3) == LM_STOP_BUDGET);
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 7));
	LM_CHECK(peek(02000777) == lm_q_make(LM_CDR_ERROR, LM_DTP_FIX, 5));
	setup();
	LM_CHECK(run_misc(M_NCONS, n, 1) == LM_STOP_BUDGET);
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 5));
	LM_CHECK(peek(02000777) == lm_q_with_cdr_code(NIL_WORD, LM_CDR_ERROR));
	LM_CHECK(vm.state.sp == SP - 1);
	setup();
	LM_CHECK(run_misc(M_LIST, n, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.sp == SP);
}

LM_TEST(alloc_allocate_and_initialize_makes_a_flonum)
{
	const lm_q_t args[] = { fix(LM_DTP_EXTENDED_NUMBER), fix(LM_DTP_HEADER),
	    fix(LM_HEADER_TYPE_FLONUM << LM_HEADER_TYPE_FIELD_POS), 0x12345678u,
	    fix(EXTRA), fix(2) };
	const lm_q_t one[] = { fix(1) };
	const lm_q_t neg[] = { fix(LM_Q_POINTER_MASK) };

	setup();
	LM_CHECK(run_misc(M_AAI, args, 6) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(0171634) && vm.state.sp == SP - 6);
	LM_CHECK(peek(0171634) == flonum_header());
	LM_CHECK(peek(0171635) == 0x12345678u);
	setup();
	LM_CHECK(run_misc(M_AAI, one, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP FIXNUM-GREATER-THAN-1 PP 5") &&
	    vm.state.sp == SP);
	setup();
	LM_CHECK(run_misc(M_AAI, neg, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP POSITIVE-FIXNUM M-B NIL") &&
	    vm.state.sp == SP - 1);
}

LM_TEST(alloc_allocate_and_initialize_array_with_a_leader)
{
	const uint32_t h = LM_ARRAY_LEADER_BIT_MASK |
	    (LM_ART_STRING << LM_ARRAY_TYPE_FIELD_POS) |
	    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS) | 4u;
	const lm_q_t args[] = { fix(h), fix(4), fix(1), fix(EXTRA), fix(5) };
	const lm_q_t error[] = { fix(0), fix(0), fix(0), fix(EXTRA), fix(2) };
	const lm_q_t nil[] = { NIL_WORD };

	setup();
	LM_CHECK(run_misc(M_AAIA, args, 5) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_ARRAY_POINTER, 0171637));
	LM_CHECK(peek(0171634) == lm_q_make(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_ARRAY_LEADER << LM_HEADER_TYPE_FIELD_POS) | 3u));
	LM_CHECK(peek(0171635) == lm_q_with_cdr_code(NIL_WORD, LM_CDR_NEXT));
	LM_CHECK(peek(0171636) == fix(1));
	LM_CHECK(peek(0171637) == lm_q_make(0, LM_DTP_ARRAY_HEADER, h));
	LM_CHECK(peek(0171640) == 0);
	setup();
	LM_CHECK(run_misc(M_AAIA, error, 5) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(peek(0171634) == lm_q_make(0, LM_DTP_ARRAY_HEADER, 0));
	setup();
	LM_CHECK(run_misc(M_AAIA, nil, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP POSITIVE-FIXNUM PP NIL") && vm.state.sp == SP);
}

LM_TEST(alloc_pointer_and_gc_rows)
{
	const lm_q_t mp[] = { fix(LM_DTP_LOCATIVE), lm_q_make(3, LM_DTP_LIST, 7) };
	const lm_q_t mpo[] = { fix(LM_DTP_LOCATIVE), lm_q_make(0, LM_DTP_LIST, 7),
	    fix(2) };
	const lm_q_t work[] = { fix(LM_Q_POINTER_MASK) };
	const lm_q_t reset[] = { fix(5) };

	setup();
	LM_CHECK(run_misc(M_MAKE_POINTER, mp, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_LOCATIVE, 7));
	setup();
	LM_CHECK(run_misc(M_MAKE_POINTER_OFFSET, mpo, 3) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == lm_q_make(0, LM_DTP_LOCATIVE, 9) &&
	    vm.state.sp == SP - 3);
	setup();
	vm.a_memory[0166] = 010;
	LM_CHECK(run_misc(M_GC_CONS_WORK, work, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.a_memory[0166] == 4 && vm.state.t == NIL_WORD);
	setup();
	vm.state.scav[3] = 5;
	vm.state.scav[1] = 9;
	LM_CHECK(run_misc(M_GC_SCAV_RESET, reset, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == T_WORD && vm.state.scav[1] == 0);
	LM_CHECK(vm.state.lcons_cache[0] == 0 && vm.state.scons_cache[0] == 0);
}

LM_TEST(alloc_copy_whose_allocation_overflows_the_extra_pdl_stops)
{
	setup();
	flonum_at(0171634);
	vm.a_memory[0133] = fix(EXTRA);
	vm.state.scons_cache[0] = 0;
	poke(LM_AREA_ORIGIN_REGION_FREE_POINTER + EXTRA, fix(045400));
	poke(SP, ext(0171634)); /* a PDL word the purge would copy again */
	LM_CHECK(!lm_t0_write_tested(&vm, &ins, CELL, ext(0171634), "t"));
	LM_CHECK(vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    vm.state.stop.operands[0] == fix(EXTRA));
}

LM_TEST(alloc_nested_copies_stop_at_the_runtime_limit)
{
	setup();
	/* 20 rationals, each one's word 1 pointing to the next. */
	for (uint32_t i = 0; i < 20; i++) {
		poke(0171400 + 3 * i, lm_q_make(0, LM_DTP_HEADER,
		    LM_HEADER_TYPE_RATIONAL << LM_HEADER_TYPE_FIELD_POS));
		poke(0171401 + 3 * i, i == 19 ? fix(1) : ext(0171403 + 3 * i));
		poke(0171402 + 3 * i, fix(2));
	}
	LM_CHECK(!lm_t0_write_tested(&vm, &ins, CELL, ext(0171400), "t"));
	LM_CHECK(vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    same(vm.state.stop.what,
	    "extra-PDL copies nested past the runtime's limit"));
}

/*
 * RPLACD of NIL on a CDR-NIL cell runs the write test on the unchanged car
 * (instruction contract 19.3): %MAKE-LIST's fill is an untested store, so
 * a one-element list of an extra-PDL flonum keeps the PDL pointer until
 * the RPLACD copies the flonum out and rewrites the car.
 */
LM_TEST(alloc_rplacd_of_nil_on_a_cdr_nil_cell_copies_an_extra_pdl_car)
{
	const lm_q_t make[] = { ext(0171634), NIL_WORD, fix(1) };
	const lm_q_t cell = lm_q_make(0, LM_DTP_LIST, 02000776);

	setup();
	flonum_at(0171634);
	LM_CHECK(run_misc(M_MAKE_LIST, make, 3) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == cell);
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NIL, LM_DTP_EXTENDED_NUMBER,
	    0171634));
	vm.state.pc = CODE_PC;
	vm.state.sp = SP;
	LM_CHECK(run_misc(M_RPLACD, (const lm_q_t[]){ cell, NIL_WORD }, 2) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == cell);
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NIL, LM_DTP_EXTENDED_NUMBER,
	    04746455));
	LM_CHECK(peek(04746455) == flonum_header() && peek(04746456) == 012345u);
	LM_CHECK(peek(0171634) == lm_q_make(LM_CDR_ERROR, LM_DTP_HEADER_FORWARD,
	    04746455));

	/* A stack-closure car stops, as the list store's write test does. */
	poke(02000776, lm_q_make(LM_CDR_NIL, LM_DTP_STACK_CLOSURE, SP - 4));
	vm.state.pc = CODE_PC;
	vm.state.sp = SP;
	LM_CHECK(run_misc(M_RPLACD, (const lm_q_t[]){ cell, NIL_WORD }, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(peek(02000776) == lm_q_make(LM_CDR_NIL, LM_DTP_STACK_CLOSURE,
	    SP - 4));
}

/*
 * The clean passes over a DTP-STACK-CLOSURE word (allocator contract 12),
 * as the CADR's PDL-buffer dump does, and still tests the words after it.
 */
LM_TEST(alloc_clean_pdl_passes_over_a_stack_closure)
{
	const lm_q_t closure = lm_q_make(LM_CDR_NEXT, LM_DTP_STACK_CLOSURE,
	    SP - 4);

	setup();
	flonum_at(0171634);
	poke(SP - 1, closure);
	poke(SP, ext(0171634));
	LM_CHECK(lm_t0_alloc_clean_pdl(&vm, &ins, SP - 1, SP));
	LM_CHECK(peek(SP - 1) == closure);
	LM_CHECK(peek(SP) == ext(04746455));
}
