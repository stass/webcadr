/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The misc rows of docs/instruction-contract.md sections 19.2 to 19.8
 * (src/core/op_store.c), with %AREA-NUMBER (lm_area_number) and the page
 * representation (lm_pager_representation) RPLACD's forwarding path
 * reads. The memory image is synthetic, with invented values; the tests
 * named after a worked example (19.14) check it.
 *
 * Areas: 040 the default area (region 041 at 2000000, NEW LIST, the list
 * cons cache from 2000776), 056 an area of two regions (055 at 4000000,
 * then 056 at 4740000, STRUCTURE). The address-space map gives 2000000's
 * quantum to region 041 and 4000000's to region 055. The frame: ap =
 * 700000, sp = 700010; NIL is SYMBOL 400000 and T SYMBOL 400005, with
 * the error modes' initial values (12.2). The running FEF is at 200000,
 * its code from PC 60. List cells are at 2000400, structure words at
 * 4000400, symbols at 400000, other data at 1100000.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/pager.h"
#include "lm/region.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES 64u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        0700000u
#define SP        0700010u
#define LIST_AT   02000400u /* region 041, LIST */
#define STRUCT_AT 04000400u /* region 055, STRUCTURE */
#define SYM_AT    0400010u  /* a symbol's header, its cells after it */
#define DATA_AT   01100000u /* no region */

#define NIL_WORD lm_q_make(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD   lm_q_make(0, LM_DTP_SYMBOL, 0400005u)
#define T_START  fix(1)

#define INITIAL_MODES ((1u << LM_M_FLAGS_CAR_SYM_MODE_POS) | \
	(1u << LM_M_FLAGS_CDR_SYM_MODE_POS))

enum { D_IGNORE, D_PDL };
enum { CONS_AREA = 040, WS_AREA = 056 };
enum { M_ASSQ = 210, M_RPLACA = 215, M_RPLACD, M_NUMBERP = 235,
    M_VALUE_CELL_LOCATION = 241, M_P_LDB = 314, M_P_DPB, M_ARRAY_LENGTH = 361,
    M_FBOUNDP = 380, M_STRINGP, M_POINTER_DIFFERENCE = 408, M_SETCAR = 468,
    M_SETCDR, M_NAMED_STRUCTURE_P = 510, M_FIXNUMP = 512,
    M_PACKAGE_CELL_LOCATION = 536 };

static lm_t vm;
static uint32_t next_frame;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

static lm_q_t
fix(uint32_t v)
{
	return w(0, LM_DTP_FIX, v & LM_Q_POINTER_MASK);
}

static lm_q_t
list(uint32_t p)
{
	return w(0, LM_DTP_LIST, p);
}

static lm_q_t
sym(uint32_t p)
{
	return w(0, LM_DTP_SYMBOL, p);
}

static lm_q_t
end(uint32_t area)
{
	return fix(LM_Q_BOXED_SIGN_BIT_MASK | area);
}

static lm_q_t
bits(uint32_t space, uint32_t rep)
{
	return fix((space << LM_REGION_SPACE_TYPE_POS) |
	    (rep << LM_REGION_REPRESENTATION_TYPE_POS) |
	    (1u << LM_REGION_OLDSPACE_META_BIT_POS) |
	    (1u << LM_REGION_EXTRA_PDL_META_BIT_POS));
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

/* Maps `page` with representation type rep in its PHT2 meta bits. */
static void
map(uint32_t page, uint32_t rep)
{
	uint32_t x = test_pht_insert(page, LM_PHT_SWAP_NORMAL, next_frame++,
	    LM_PHT_MAP_READ_WRITE, 0);
	lm_q_t e2 = 0;

	LM_CHECK(x != UINT32_MAX);
	LM_CHECK(lm_mem_read_phys(test_pht_first + x + 1u, &e2) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(test_pht_first + x + 1u,
	    e2 | (rep << LM_REGION_REPRESENTATION_TYPE_POS)) == LM_MEM_OK);
}

static void
region(uint32_t r, uint32_t origin, uint32_t length, lm_q_t b, uint32_t fp,
    lm_q_t thread)
{
	uint32_t q = origin / LM_ADDRESS_SPACE_QUANTUM_SIZE;
	lm_vaddr_t m = LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + q / 4u;

	poke(LM_AREA_ORIGIN_REGION_ORIGIN + r, fix(origin));
	poke(LM_AREA_ORIGIN_REGION_LENGTH + r, fix(length));
	poke(LM_AREA_ORIGIN_REGION_BITS + r, b);
	poke(LM_AREA_ORIGIN_REGION_FREE_POINTER + r, fix(fp));
	poke(LM_AREA_ORIGIN_REGION_LIST_THREAD + r, thread);
	poke(m, peek(m) | (r << (8u * (q % 4u))));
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
		LM_AREA_ORIGIN_AREA_MAXIMUM_SIZE, FEF_AT, FEF_AT + 0400,
		AP - 0400, AP, 0400000, LIST_AT, 02000400 + 0400, DATA_AT,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	next_frame = 0;
	for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		map(pages[i] >> LM_PAGE_BITS, LM_REGION_REPRESENTATION_TYPE_LIST);
	map(STRUCT_AT >> LM_PAGE_BITS, LM_REGION_REPRESENTATION_TYPE_STRUCTURE);

	poke(FEF_AT + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(AP - 1, fix(3));
	poke(AP, w(0, LM_DTP_FEF_POINTER, FEF_AT));

	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + CONS_AREA, fix(041));
	region(041, 02000000, 0100000, bits(LM_REGION_SPACE_NEW, 0), 0776,
	    end(CONS_AREA));
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + WS_AREA, fix(055));
	region(055, 04000000, 0400000, bits(LM_REGION_SPACE_NEW, 1), 0,
	    fix(056));
	region(056, 04740000, 01000000, bits(LM_REGION_SPACE_COPY, 1), 06455,
	    end(WS_AREA));

	vm = (lm_t){
		.state = {
			.fef = w(0, LM_DTP_FEF_POINTER, FEF_AT), .pc = CODE_PC,
			.ap = AP, .ipmark = AP, .sp = SP, .t = T_START,
			.lcons_cache = { fix(CONS_AREA), 041, fix(02000776),
			    fix(02001000), 02000000 },
		},
		.pdl_origin = AP - 0100, .pdl_limit = AP + 0377,
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	vm.a_memory[042] = fix(CONS_AREA);
	vm.a_memory[LM_MVAR_MODE_FLAGS - LM_WINDOW_BASE] = INITIAL_MODES;
	vm.a_memory[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS] = fix(077000000);
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | ((number >> 9) << 13) | (13u << 9) |
	    (number & 0777u));
}

/* Runs misc `number` on args[0..n-1], the last at sp, on the machine as
 * it is. */
static lm_run_t
again(unsigned number, unsigned dest, const lm_q_t *args, size_t n)
{
	vm.state.pc = CODE_PC;
	vm.state.sp = SP;
	vm.state.t = T_START;
	vm.state.icount = 0;
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), args[i]);
	poke(FEF_AT + CODE_PC / 2, misc(number, dest));
	return lm_run(&vm, 1);
}

static lm_run_t
run(unsigned number, const lm_q_t *args, size_t n)
{
	setup();
	return again(number, D_IGNORE, args, n);
}

static lm_run_t
run1(unsigned number, lm_q_t arg)
{
	return run(number, &arg, 1);
}

static lm_run_t
run2(unsigned number, lm_q_t a, lm_q_t b)
{
	const lm_q_t args[] = { a, b };

	return run(number, args, 2);
}

/* It completed with t, n arguments popped. */
static bool
gave(lm_q_t t, unsigned n)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET && vm.state.t == t &&
	    vm.state.sp == SP - n;
}

/* It trapped at `name` with sp at SP - popped. */
static bool
trapped(const char *name, unsigned popped)
{
	return vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    same(vm.state.stop.trap, name) && vm.state.icount == 0 &&
	    vm.state.pc == CODE_PC + 1 && vm.state.sp == SP - popped;
}

/* It stopped by `reason`, not a trap, with the state as at its start:
 * sp, t and the n arguments args[]. */
static bool
stopped_at_start(lm_run_t reason, const lm_q_t *args, size_t n)
{
	const lm_stop_t *s = &vm.state.stop;
	bool intact = true;

	for (size_t i = 0; i < n; i++)
		intact = intact && peek(SP - (lm_vaddr_t)(n - 1 - i)) == args[i];
	return s->reason == reason && s->trap == NULL && s->what != NULL &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.sp == SP && vm.state.t == T_START && intact;
}

/* RPLACA, SETCAR (19.3): the car stored keeping the cell's CDR code. */
LM_TEST(store_rplaca_and_setcar_store_the_car_keeping_its_cdr_code)
{
	const lm_q_t v = w(LM_CDR_NIL, LM_DTP_FIX, 7);

	LM_CHECK(run2(M_RPLACA, list(LIST_AT), v) == LM_STOP_BUDGET);
	LM_CHECK(gave(list(LIST_AT), 2));
	LM_CHECK(peek(LIST_AT) == w(LM_CDR_NORMAL, LM_DTP_FIX, 7));

	setup();
	poke(DATA_AT, w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0123));
	LM_CHECK(again(M_SETCAR, D_PDL, (const lm_q_t[]){
	    w(0, LM_DTP_LOCATIVE, DATA_AT), v }, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(7) && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP - 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
	LM_CHECK(peek(DATA_AT) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
}

LM_TEST(store_rplaca_of_another_type_traps_and_of_an_instance_stops)
{
	const lm_q_t inst[] = { w(0, LM_DTP_INSTANCE, DATA_AT), fix(7) };

	LM_CHECK(run2(M_RPLACA, fix(5), fix(7)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6333 ARGTYP CONS M-S 0 RPLACA", 2));
	LM_CHECK(vm.state.stop.address == fix(5));
	LM_CHECK(run2(M_SETCAR, NIL_WORD, fix(7)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6333 ARGTYP CONS M-S 0 RPLACA", 2));

	LM_CHECK(run(M_RPLACA, inst, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, inst, 2));
}

/* The worked example "RPLACD of a full cons" (19.14). */
LM_TEST(store_worked_example_rplacd_of_a_full_cons)
{
	setup();
	poke(LIST_AT, w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
	poke(LIST_AT + 1, w(LM_CDR_ERROR, LM_DTP_FIX, 2));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){ list(LIST_AT),
	    fix(7) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(list(LIST_AT), 2));
	LM_CHECK(peek(LIST_AT + 1) == w(LM_CDR_ERROR, LM_DTP_FIX, 7));
	LM_CHECK(peek(LIST_AT) == w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
}

/* The worked example "SETCDR of a locative" (19.14). */
LM_TEST(store_worked_example_setcdr_of_a_locative)
{
	setup();
	poke(DATA_AT + 5, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(M_SETCDR, D_IGNORE, (const lm_q_t[]){
	    w(0, LM_DTP_LOCATIVE, DATA_AT + 5), sym(SYM_AT) }, 2) ==
	    LM_STOP_BUDGET);
	LM_CHECK(gave(sym(SYM_AT), 2));
	LM_CHECK(peek(DATA_AT + 5) == w(LM_CDR_NEXT, LM_DTP_SYMBOL, SYM_AT));
}

/* A symbol's cdr is its property list in mode 3 only, NIL included. */
LM_TEST(store_rplacd_of_a_symbol_stores_its_property_cell_in_mode_3)
{
	for (uint32_t mode = 0; mode < 4; mode++) {
		setup();
		vm.a_memory[LM_MVAR_MODE_FLAGS - LM_WINDOW_BASE] =
		    mode << LM_M_FLAGS_CDR_SYM_MODE_POS;
		poke(0400000 + 3, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
		if (mode == 3) {
			LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){
			    NIL_WORD, fix(7) }, 2) == LM_STOP_BUDGET);
			LM_CHECK(gave(NIL_WORD, 2));
			LM_CHECK(peek(0400000 + 3) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
		} else {
			LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){
			    NIL_WORD, fix(7) }, 2) == LM_STOP_UNIMPLEMENTED);
			LM_CHECK(trapped("6366 ARGTYP CONS M-S 0 RPLACD", 2));
			LM_CHECK(peek(0400000 + 3) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
		}
	}
}

LM_TEST(store_rplacd_traps_on_another_type_and_a_cdr_error_cell)
{
	const lm_q_t inst[] = { w(0, LM_DTP_INSTANCE, DATA_AT), fix(7) };

	LM_CHECK(run2(M_RPLACD, fix(5), fix(7)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6365 ARGTYP CONS M-S 0 RPLACD", 2));

	setup();
	poke(LIST_AT, w(LM_CDR_ERROR, LM_DTP_FIX, 1));
	LM_CHECK(again(M_SETCDR, D_IGNORE, (const lm_q_t[]){ list(LIST_AT),
	    fix(7) }, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6375 BAD-CDR-CODE VMA", 2));
	LM_CHECK(vm.state.stop.address == list(LIST_AT));

	LM_CHECK(run(M_SETCDR, inst, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, inst, 2));
}

LM_TEST(store_rplacd_of_a_cdr_nil_cell_with_nil_stores_nothing)
{
	setup();
	poke(LIST_AT, w(LM_CDR_NIL, LM_DTP_FIX, 1));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){ list(LIST_AT),
	    NIL_WORD }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(list(LIST_AT), 2));
	LM_CHECK(peek(LIST_AT) == w(LM_CDR_NIL, LM_DTP_FIX, 1));
	LM_CHECK(peek(02000776) == 0);
}

/*
 * The forwarding path (19.3 step 3, MQ1's reading): the cell moves to a
 * new full cons of its area, from the list cons cache, and the old word
 * becomes a header forward to it. CDR-NIL with another v does the same.
 */
LM_TEST(store_rplacd_of_a_cdr_next_cell_forwards_it_to_a_new_cons)
{
	for (uint32_t code = LM_CDR_NIL; code <= LM_CDR_NEXT; code++) {
		setup();
		poke(LIST_AT, w(code, LM_DTP_SYMBOL, SYM_AT));
		poke(LIST_AT + 1, w(LM_CDR_NIL, LM_DTP_FIX, 2));
		LM_CHECK(again(M_SETCDR, D_PDL, (const lm_q_t[]){
		    list(LIST_AT), w(LM_CDR_NEXT, LM_DTP_FIX, 7) }, 2) ==
		    LM_STOP_BUDGET);
		LM_CHECK(vm.state.t == fix(7) && vm.state.sp == SP - 1);
		LM_CHECK(peek(LIST_AT) == w(0, LM_DTP_HEADER_FORWARD, 02000776));
		LM_CHECK(peek(02000776) ==
		    w(LM_CDR_NORMAL, LM_DTP_SYMBOL, SYM_AT));
		LM_CHECK(peek(02000777) == w(LM_CDR_ERROR, LM_DTP_FIX, 7));
		LM_CHECK(peek(LIST_AT + 1) == w(LM_CDR_NIL, LM_DTP_FIX, 2));
	}
}

/* Through the forward, the next RPLACD stores at the new cons's cdr. */
LM_TEST(store_rplacd_after_the_forward_follows_it)
{
	setup();
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){ list(LIST_AT),
	    fix(7) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(list(LIST_AT), 2));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){ list(LIST_AT),
	    fix(9) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(peek(02000777) == w(LM_CDR_ERROR, LM_DTP_FIX, 9));
}

LM_TEST(store_rplacd_of_a_cell_on_a_structure_page_traps_6414)
{
	setup();
	poke(STRUCT_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){
	    list(STRUCT_AT), fix(7) }, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6414 RPLACD-WRONG-REPRESENTATION-TYPE M-S", 0));
	LM_CHECK(peek(SP - 1) == list(STRUCT_AT) && peek(SP) == list(STRUCT_AT));
	LM_CHECK(peek(STRUCT_AT) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
}

/* The forwarding path's pushes past the PDL's limit stop as at start. */
LM_TEST(store_rplacd_forwarding_without_pdl_room_stops_as_at_its_start)
{
	const lm_q_t args[] = { list(LIST_AT), fix(7) };

	setup();
	vm.pdl_limit = SP + 1;
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(M_RPLACD, D_IGNORE, args, 2) != LM_STOP_BUDGET);
	LM_CHECK(stopped_at_start(vm.state.stop.reason, args, 2));
	LM_CHECK(peek(LIST_AT) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
}

/* lm_t0_rplacd, the nonlocal package's step: no pop, t unchanged. */
LM_TEST(store_lm_rplacd_neither_pops_nor_sets_t)
{
	insn_t in;

	setup();
	in = (insn_t){ .fef = vm.state.fef, .pc = CODE_PC, .row = "test" };
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(lm_t0_rplacd(&vm, &in, w(LM_CDR_NIL, LM_DTP_LIST, LIST_AT),
	    w(LM_CDR_NEXT, LM_DTP_FIX, 7)));
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_START);
	LM_CHECK(peek(LIST_AT) == w(0, LM_DTP_HEADER_FORWARD, 02000776));
	LM_CHECK(peek(02000777) == w(LM_CDR_ERROR, LM_DTP_FIX, 7));
	LM_CHECK(lm_t0_rplacd(&vm, &in, w(0, LM_DTP_LOCATIVE, DATA_AT),
	    sym(SYM_AT)));
	LM_CHECK(peek(DATA_AT) == sym(SYM_AT));
}

/* %AREA-NUMBER follows the region list thread to its end marker. */
LM_TEST(store_area_number_follows_the_region_thread)
{
	uint32_t area = 0;

	setup();
	LM_CHECK(lm_area_number(&vm, LIST_AT, &area) == LM_MEM_OK &&
	    area == CONS_AREA);
	LM_CHECK(lm_area_number(&vm, STRUCT_AT, &area) == LM_MEM_OK &&
	    area == WS_AREA);
	LM_CHECK(lm_area_number(&vm, DATA_AT, &area) == LM_MEM_OK &&
	    area == LM_REGION_NONE);
	poke(LM_AREA_ORIGIN_REGION_LIST_THREAD + 056, fix(055));
	LM_CHECK(lm_area_number(&vm, STRUCT_AT, &area) == LM_MEM_BAD_TABLE);
	poke(LM_AREA_ORIGIN_REGION_LIST_THREAD + 056, fix(0400));
	LM_CHECK(lm_area_number(&vm, STRUCT_AT, &area) == LM_MEM_BAD_TABLE);
}

/* A cell outside every region conses in the default area (spec NIL). */
LM_TEST(store_rplacd_of_a_cell_in_no_region_conses_in_the_default_area)
{
	setup();
	poke(DATA_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){ list(DATA_AT),
	    fix(7) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(peek(DATA_AT) == w(0, LM_DTP_HEADER_FORWARD, 02000776));
}

LM_TEST(store_page_representation_reads_the_meta_bits)
{
	uint32_t rep = 9;

	setup();
	LM_CHECK(lm_pager_representation(&vm, LIST_AT, &rep) == LM_MEM_OK &&
	    rep == LM_REGION_REPRESENTATION_TYPE_LIST);
	LM_CHECK(lm_pager_representation(&vm, STRUCT_AT + 5, &rep) ==
	    LM_MEM_OK && rep == LM_REGION_REPRESENTATION_TYPE_STRUCTURE);
	LM_CHECK(lm_pager_representation(&vm, 06000000, &rep) ==
	    LM_MEM_BAD_TABLE);
	LM_CHECK(lm_pager_representation(&vm, LM_PAGED_LIMIT, &rep) ==
	    LM_MEM_BAD_ARGUMENT);
}

/* VALUE- and PACKAGE-CELL-LOCATION (19.4): a locative, nothing read. */
LM_TEST(store_cell_locations_give_locatives_and_trap_unpopped)
{
	LM_CHECK(run1(M_VALUE_CELL_LOCATION, w(LM_CDR_NEXT, LM_DTP_SYMBOL,
	    SYM_AT)) == LM_STOP_BUDGET);
	LM_CHECK(gave(w(0, LM_DTP_LOCATIVE, SYM_AT + 1), 1));
	LM_CHECK(run1(M_PACKAGE_CELL_LOCATION, sym(SYM_AT)) == LM_STOP_BUDGET);
	LM_CHECK(gave(w(0, LM_DTP_LOCATIVE, SYM_AT + 4), 1));
	LM_CHECK(run1(M_PACKAGE_CELL_LOCATION, sym(0600000)) == LM_STOP_BUDGET);
	LM_CHECK(gave(w(0, LM_DTP_LOCATIVE, 0600004), 1));
	LM_CHECK(run1(M_VALUE_CELL_LOCATION, list(LIST_AT)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7773 ARGTYP SYMBOL PP T", 0));
	LM_CHECK(run1(M_PACKAGE_CELL_LOCATION, fix(3)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7773 ARGTYP SYMBOL PP T", 0));
}

/* FBOUNDP (19.4): NIL for a DTP-NULL function cell, T otherwise. */
LM_TEST(store_fboundp_tests_the_function_cell_for_null)
{
	setup();
	poke(SYM_AT + 2, w(0, LM_DTP_NULL, SYM_AT));
	LM_CHECK(again(M_FBOUNDP, D_IGNORE, (const lm_q_t[]){ sym(SYM_AT) },
	    1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
	poke(SYM_AT + 2, w(0, LM_DTP_FEF_POINTER, FEF_AT));
	LM_CHECK(again(M_FBOUNDP, D_IGNORE, (const lm_q_t[]){ sym(SYM_AT) },
	    1) == LM_STOP_BUDGET);
	LM_CHECK(gave(T_WORD, 1));
	LM_CHECK(again(M_FBOUNDP, D_IGNORE, (const lm_q_t[]){ fix(1) }, 1) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10155 ARGTYP SYMBOL PP 0 XBOUNP1", 0));
}

/* NUMBERP and FIXNUMP (19.5) over every data type. */
LM_TEST(store_numberp_and_fixnump_over_every_data_type)
{
	for (uint32_t type = 0; type < 32; type++) {
		const lm_q_t x = w(LM_CDR_NEXT, type, 0123);
		bool number = type == LM_DTP_FIX ||
		    type == LM_DTP_EXTENDED_NUMBER || type == LM_DTP_SMALL_FLONUM;
		bool halts = type == LM_DTP_TRAP ||
		    (type >= LM_DTP_GC_FORWARD && type <= LM_DTP_BODY_FORWARD) ||
		    type == LM_DTP_SELF_REF_POINTER || type > LM_DTP_CHARACTER;

		if (halts) {
			LM_CHECK(run1(M_NUMBERP, x) == LM_STOP_HALT);
			LM_CHECK(stopped_at_start(LM_STOP_HALT, &x, 1));
		} else {
			LM_CHECK(run1(M_NUMBERP, x) == LM_STOP_BUDGET);
			LM_CHECK(gave(number ? T_WORD : NIL_WORD, 1));
		}
		LM_CHECK(run1(M_FIXNUMP, x) == LM_STOP_BUDGET);
		LM_CHECK(gave(type == LM_DTP_FIX ? T_WORD : NIL_WORD, 1));
	}
}

static lm_q_t
array_header(uint32_t type, uint32_t rank, uint32_t flags, uint32_t length)
{
	return w(0, LM_DTP_ARRAY_HEADER, (type << LM_ARRAY_TYPE_FIELD_POS) |
	    (rank << LM_ARRAY_NUMBER_DIMENSIONS_POS) | flags | length);
}

static lm_q_t
array(uint32_t p)
{
	return w(0, LM_DTP_ARRAY_POINTER, p);
}

/* STRINGP (19.5): rank 1 and a string type; the header type unchecked. */
LM_TEST(store_stringp_reads_rank_and_type)
{
	const struct {
		lm_q_t header;
		bool   string;
	} cases[] = {
		{ array_header(LM_ART_STRING, 1, 0, 5), true },
		{ array_header(LM_ART_FAT_STRING, 1, 0, 5), true },
		{ array_header(LM_ART_STRING, 2, 0, 5), false },
		{ array_header(LM_ART_Q, 1, 0, 5), false },
		{ w(0, LM_DTP_HEADER, (LM_ART_STRING << LM_ARRAY_TYPE_FIELD_POS) |
		    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS)), true },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		setup();
		poke(DATA_AT, cases[i].header);
		LM_CHECK(again(M_STRINGP, D_IGNORE, (const lm_q_t[]){
		    array(DATA_AT) }, 1) == LM_STOP_BUDGET);
		LM_CHECK(gave(cases[i].string ? T_WORD : NIL_WORD, 1));
	}
	LM_CHECK(run1(M_STRINGP, w(0, LM_DTP_STACK_GROUP, DATA_AT)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
}

#define NAMED LM_ARRAY_NAMED_STRUCTURE_FLAG_MASK
#define LEADER LM_ARRAY_LEADER_BIT_MASK

/* NAMED-STRUCTURE-P (19.5): leader element 1, else element 0. */
LM_TEST(store_named_structure_p_reads_the_leader_or_element_0)
{
	const lm_q_t s = sym(SYM_AT);

	/* A leader of two elements: element 1 at L - 3. */
	setup();
	poke(DATA_AT + 3, array_header(LM_ART_Q, 1, NAMED | LEADER, 2));
	poke(DATA_AT + 2, fix(2));
	poke(DATA_AT + 0, s);
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 3) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(s, 1));
	/* A leader of one element has no element 1. */
	poke(DATA_AT + 2, fix(1));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 3) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));

	/* No leader, short: element 0 at L + 1. */
	poke(DATA_AT + 4, array_header(LM_ART_Q, 1, NAMED, 3));
	poke(DATA_AT + 5, s);
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(s, 1));
	/* Rank 2 skips a dimension word; long length one more word. */
	poke(DATA_AT + 4, array_header(LM_ART_Q, 2, NAMED |
	    LM_ARRAY_LONG_LENGTH_FLAG_MASK, 0));
	poke(DATA_AT + 5, fix(6));
	poke(DATA_AT + 6, fix(2));
	poke(DATA_AT + 7, s);
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(s, 1));
	/* An empty array has no element 0. */
	poke(DATA_AT + 4, array_header(LM_ART_Q, 1, NAMED, 0));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
	/* Not a named structure. */
	poke(DATA_AT + 4, array_header(LM_ART_Q, 1, 0, 3));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
	/* Not an array. */
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){ s },
	    1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
}

LM_TEST(store_named_structure_p_of_a_closure_or_another_type)
{
	setup();
	poke(DATA_AT + 4, array_header(LM_ART_Q, 1, NAMED, 3));
	poke(DATA_AT + 5, w(0, LM_DTP_CLOSURE, DATA_AT + 020));
	poke(DATA_AT + 020, w(LM_CDR_NEXT, LM_DTP_SYMBOL, SYM_AT));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(sym(SYM_AT), 1));
	poke(DATA_AT + 020, fix(3));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
	poke(DATA_AT + 5, fix(3));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 1));
	/* A header of another data type, element 0 by the decode: 10471. */
	poke(DATA_AT + 4, w(0, LM_DTP_HEADER, NAMED |
	    LM_ARRAY_DISPLACED_BIT_MASK));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10471 DATA-TYPE-SCREWUP ARRAY", 1));
	/* The decode compares the word's own data type, not ARRAY-HEADER's. */
	map((DATA_AT + 02000) >> LM_PAGE_BITS, LM_REGION_REPRESENTATION_TYPE_LIST);
	poke(DATA_AT + 4, w(0, LM_DTP_FEF_POINTER, (DATA_AT | NAMED) + 3u));
	poke(DATA_AT + 5, sym(SYM_AT));
	LM_CHECK(again(M_NAMED_STRUCTURE_P, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 4) }, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10471 DATA-TYPE-SCREWUP ARRAY", 1));
}

/* A cell in a region of an area other than the default conses there. */
LM_TEST(store_rplacd_conses_in_the_area_of_the_cell)
{
	setup();
	region(057, 06000000, 040000, bits(LM_REGION_SPACE_NEW, 0), 0,
	    end(060));
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + 060, fix(057));
	map(06000000 >> LM_PAGE_BITS, LM_REGION_REPRESENTATION_TYPE_LIST);
	poke(06000000, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(M_RPLACD, D_IGNORE, (const lm_q_t[]){ list(06000000),
	    fix(7) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(list(06000000), 2));
	LM_CHECK(lm_q_data_type(peek(06000000)) == LM_DTP_HEADER_FORWARD);
	LM_CHECK(lm_q_pointer(peek(06000000)) >= 06000000 &&
	    lm_q_pointer(peek(06000000)) < 06040000);
	LM_CHECK(peek(lm_q_pointer(peek(06000000)) + 1) ==
	    w(LM_CDR_ERROR, LM_DTP_FIX, 7));
}

/* ARRAY-LENGTH (19.6): the index length, not the fill pointer. */
LM_TEST(store_array_length_ignores_the_fill_pointer)
{
	setup();
	poke(DATA_AT + 3, array_header(LM_ART_Q, 1, LEADER, 5));
	poke(DATA_AT + 1, fix(2)); /* the fill pointer, leader element 0 */
	LM_CHECK(again(M_ARRAY_LENGTH, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 3) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(5), 1));
	/* Long length. */
	poke(DATA_AT + 3, array_header(LM_ART_Q, 1,
	    LM_ARRAY_LONG_LENGTH_FLAG_MASK, 0));
	poke(DATA_AT + 4, fix(070000));
	LM_CHECK(again(M_ARRAY_LENGTH, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 3) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(070000), 1));
	/* Displaced: the length word at E + 1. */
	poke(DATA_AT + 3, array_header(LM_ART_Q, 1,
	    LM_ARRAY_DISPLACED_BIT_MASK, 2));
	poke(DATA_AT + 5, fix(011));
	LM_CHECK(again(M_ARRAY_LENGTH, D_IGNORE, (const lm_q_t[]){
	    array(DATA_AT + 3) }, 1) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(011), 1));
	LM_CHECK(again(M_ARRAY_LENGTH, D_IGNORE, (const lm_q_t[]){ fix(3) },
	    1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10767 ARGTYP ARRAY M-A NIL GAHDR", 1));
}

LM_TEST(store_array_length_of_a_non_header_halts_as_at_its_start)
{
	const lm_q_t a = array(DATA_AT);

	setup();
	poke(DATA_AT, fix(1));
	LM_CHECK(again(M_ARRAY_LENGTH, D_IGNORE, &a, 1) == LM_STOP_HALT);
	LM_CHECK(stopped_at_start(LM_STOP_HALT, &a, 1));
}

/* ASSQ (19.8) over a list of three elements, the second not a list. */
LM_TEST(store_assq_finds_the_first_element_with_the_key)
{
	const lm_q_t alist = list(LIST_AT);

	setup();
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_LIST, LIST_AT + 010));
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0400000));
	poke(LIST_AT + 2, w(LM_CDR_NIL, LM_DTP_LIST, LIST_AT + 012));
	poke(LIST_AT + 010, w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
	poke(LIST_AT + 011, w(LM_CDR_ERROR, LM_DTP_FIX, 10));
	poke(LIST_AT + 012, w(LM_CDR_NORMAL, LM_DTP_FIX, 2));
	poke(LIST_AT + 013, w(LM_CDR_ERROR, LM_DTP_FIX, 20));

	LM_CHECK(again(M_ASSQ, D_PDL, (const lm_q_t[]){ fix(2), alist }, 2) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == list(LIST_AT + 012) && vm.state.sp == SP - 1);
	LM_CHECK(again(M_ASSQ, D_IGNORE, (const lm_q_t[]){ fix(1), alist },
	    2) == LM_STOP_BUDGET);
	LM_CHECK(gave(list(LIST_AT + 010), 2));
	LM_CHECK(again(M_ASSQ, D_IGNORE, (const lm_q_t[]){ fix(3), alist },
	    2) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 2));
	LM_CHECK(again(M_ASSQ, D_IGNORE, (const lm_q_t[]){ fix(3), NIL_WORD },
	    2) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 2));
	/* An element that is a number traps in the CAR step, its cdr pushed. */
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_FIX, 5));
	LM_CHECK(again(M_ASSQ, D_IGNORE, (const lm_q_t[]){ fix(2), alist },
	    2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP", 1));
	LM_CHECK(peek(SP - 1) == list(LIST_AT + 2) && vm.state.t == fix(5));
}

LM_TEST(store_assq_of_a_circular_alist_stops_as_at_its_start)
{
	const lm_q_t args[] = { fix(3), list(LIST_AT) };

	setup();
	poke(LIST_AT, w(LM_CDR_NORMAL, LM_DTP_SYMBOL, 0400000));
	poke(LIST_AT + 1, w(LM_CDR_ERROR, LM_DTP_LIST, LIST_AT));
	LM_CHECK(again(M_ASSQ, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, args, 2));
}

/* %POINTER-DIFFERENCE (19.7): modulo 2^25, any data types. */
LM_TEST(store_pointer_difference_wraps_in_25_bits)
{
	LM_CHECK(run2(M_POINTER_DIFFERENCE, list(0100), w(LM_CDR_NEXT,
	    LM_DTP_SYMBOL, 040)) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(040), 2));
	LM_CHECK(run2(M_POINTER_DIFFERENCE, fix(1), fix(3)) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(LM_Q_POINTER_MASK - 1u), 2));
}

/* The worked example "%P-LDB" (19.14), and the other outcomes. */
LM_TEST(store_worked_example_p_ldb)
{
	const lm_q_t big[] = { fix((33u << 6) | 4u), fix(DATA_AT) };

	setup();
	poke(DATA_AT, 0xC5001234u);
	LM_CHECK(again(M_P_LDB, D_IGNORE, (const lm_q_t[]){ fix(03010),
	    fix(DATA_AT) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(0xC5), 2));
	LM_CHECK(again(M_P_LDB, D_IGNORE, (const lm_q_t[]){
	    w(0, LM_DTP_CHARACTER, 040 << 6 | 4u), list(DATA_AT) }, 2) ==
	    LM_STOP_BUDGET);
	LM_CHECK(gave(fix(0x4), 2));
	LM_CHECK(again(M_P_LDB, D_IGNORE, (const lm_q_t[]){ fix(07700),
	    fix(DATA_AT) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(0), 2));
	LM_CHECK(again(M_P_LDB, D_IGNORE, (const lm_q_t[]){ NIL_WORD,
	    fix(DATA_AT) }, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6726 ARGTYP FIXNUM PP 0", 1));
	LM_CHECK(again(M_P_LDB, D_IGNORE, (const lm_q_t[]){ fix(26),
	    fix(DATA_AT) }, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6731 ARGTYP FIXNUM-FIELD PP 0", 1));
	LM_CHECK(again(M_P_LDB, D_IGNORE, big, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, big, 2));
}

/* %P-DPB (19.7): a raw write of the byte; size 0 gives the pointer. */
LM_TEST(store_p_dpb_replaces_the_byte_by_a_raw_write)
{
	const lm_q_t past[] = { fix(0xF), fix((30u << 6) | 4u), fix(DATA_AT) };

	setup();
	poke(DATA_AT, 0xC5001234u);
	LM_CHECK(again(M_P_DPB, D_IGNORE, (const lm_q_t[]){ fix(0x3A),
	    fix(03010), fix(DATA_AT) }, 3) == LM_STOP_BUDGET);
	LM_CHECK(gave(NIL_WORD, 3));
	LM_CHECK(peek(DATA_AT) == 0x3A001234u);
	LM_CHECK(again(M_P_DPB, D_IGNORE, (const lm_q_t[]){ NIL_WORD,
	    fix(0), fix(DATA_AT) }, 3) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(0x1234u), 3) && peek(DATA_AT) == 0x3A001234u);
	LM_CHECK(again(M_P_DPB, D_IGNORE, (const lm_q_t[]){ fix(0xFFFFFFu),
	    fix(32), list(DATA_AT) }, 3) == LM_STOP_BUDGET);
	LM_CHECK(peek(DATA_AT) == fix(0xFFFFFFu));
	LM_CHECK(again(M_P_DPB, D_IGNORE, (const lm_q_t[]){ fix(1),
	    NIL_WORD, fix(DATA_AT) }, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7112 ARGTYP FIXNUM PP 1", 1));
	LM_CHECK(again(M_P_DPB, D_IGNORE, past, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, past, 3));
	LM_CHECK(peek(DATA_AT) == fix(0xFFFFFFu));
}

/* A row that needs NIL and T stops while they are unknown. */
LM_TEST(store_rows_without_nil_and_t_stop)
{
	const lm_q_t x = sym(SYM_AT);

	setup();
	vm.nil_known = false;
	LM_CHECK(again(M_FIXNUMP, D_IGNORE, &x, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED, &x, 1));
}

/* The byte boundaries: only the value's low s bits are written. */
LM_TEST(store_p_ldb_and_p_dpb_at_their_bounds)
{
	setup();
	poke(DATA_AT, 0);
	LM_CHECK(again(M_P_DPB, D_IGNORE, (const lm_q_t[]){ fix(0x1FFFFFFu),
	    fix((31u << 6) | 1u), fix(DATA_AT) }, 3) == LM_STOP_BUDGET);
	LM_CHECK(peek(DATA_AT) == 0x80000000u);
	LM_CHECK(again(M_P_DPB, D_IGNORE, (const lm_q_t[]){ fix(0x1FFFFFFu),
	    fix((4u << 6) | 3u), fix(DATA_AT) }, 3) == LM_STOP_BUDGET);
	LM_CHECK(peek(DATA_AT) == 0x80000070u);
	poke(DATA_AT, 0xFFFFFFFFu);
	LM_CHECK(again(M_P_LDB, D_IGNORE, (const lm_q_t[]){
	    fix((7u << 6) | 25u), fix(DATA_AT) }, 2) == LM_STOP_BUDGET);
	LM_CHECK(gave(fix(0x1FFFFFFu), 2));
}
