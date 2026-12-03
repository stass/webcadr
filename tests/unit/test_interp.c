/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The interpreter's run loop, operand fetch, stores and destination
 * delivery (docs/instruction-contract.md). The memory image is synthetic,
 * with invented values; it is laid out as the contract's worked examples
 * (section 8) are, and the tests named after an example check it.
 *
 * The frame: ap = 5000, the word at ap FEF-POINTER 200000, the entry
 * state at 4777 with local block origin 3, ipmark = 5000, sp = 5010 and
 * the word at 5010 FIX 7/NEXT; t is FIX 1. The running FEF is at 200000,
 * its code from PC 60; each test puts its instruction there.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/devices.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/pager.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../tools/lm/catalog_rows.h"

#define FRAMES 16u

#define FEF_AT   0200000u
#define FEF_WORDS 040u
#define CODE_PC  060u
#define AP       05000u
#define SP       05010u
#define CONSTS   01000u
#define EVCP_AT  0300100u
#define SYMBOL_AT 0400000u
#define INST_AT  0600000u
#define MAP_AT   0700000u
#define LIST_AT  0100000u
#define NODE_AT  0250000u
#define ONEQ_AT  0500000u
#define SYM_AT   (SYMBOL_AT + 010)

#define FIX(n) w(0, LM_DTP_FIX, (n))
#define NIL    w(0, LM_DTP_SYMBOL, SYMBOL_AT)
#define T_SYM  w(0, LM_DTP_SYMBOL, SYMBOL_AT + 5)
#define LIST(p) w(0, LM_DTP_LIST, (p))

/* The error modes' initial values: 1, 0, 1, 0 (section 12.2). */
#define INITIAL_MODES ((1u << LM_M_FLAGS_CAR_SYM_MODE_POS) | \
	(1u << LM_M_FLAGS_CDR_SYM_MODE_POS))

static lm_t vm;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

/* The machine's A-memory word at window address va. */
static lm_q_t *
a_word(lm_vaddr_t va)
{
	return &vm.a_memory[va - LM_WINDOW_BASE];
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

/* Puts the instruction halfwords at CODE_PC and CODE_PC + 1. */
static void
code(uint16_t first, uint16_t second)
{
	poke(FEF_AT + CODE_PC / 2, ((lm_q_t)second << 16) | first);
}

/* The examples' pages, mapped to frames 1 to SETUP_PAGES. */
static const uint32_t pages[] = {
	2, 9, 10, FEF_AT >> 8, EVCP_AT >> 8, SYMBOL_AT >> 8, INST_AT >> 8,
	MAP_AT >> 8, LIST_AT >> 8, NODE_AT >> 8, ONEQ_AT >> 8,
};
#define SETUP_PAGES (sizeof(pages) / sizeof(pages[0]))

/* The rest of setup(), on a store the caller has already configured. */
static void
setup_store(void)
{
	LM_CHECK(test_pht_declare(FRAMES - 1));
	for (uint32_t i = 0; i < SETUP_PAGES; i++)
		LM_CHECK(test_pht_map(pages[i], i + 1, LM_XLATE_READ_WRITE, 0));

	/* The FEF: no ADL, code from PC 60 to the limit PC 100. */
	poke(FEF_AT + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, w(0, LM_DTP_SYMBOL, SYMBOL_AT));
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, FIX(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, FIX(0));
	poke(FEF_AT + LM_FEFHI_MISC, FIX(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);

	/* The frame of the examples. */
	poke(AP - 1, FIX(3));
	poke(AP, w(0, LM_DTP_FEF_POINTER, FEF_AT));
	poke(SP, w(LM_CDR_NEXT, LM_DTP_FIX, 7));

	vm = (lm_t){
		.state = {
			.fef = w(0, LM_DTP_FEF_POINTER, FEF_AT), .pc = CODE_PC,
			.ap = AP, .ipmark = AP, .sp = SP, .t = FIX(1),
		},
		.pdl_origin = 04700, .pdl_limit = 05377,
		/* An empty special PDL from word 1 (sb = 0) with no room. */
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.constants_known = true, .constants_origin = CONSTS,
		.localp_known = true, .nil_known = true, .nil = NIL,
		.true_known = true, .true_value = T_SYM,
		.band = "LOD9",
	};
	*a_word(LM_MVAR_MODE_FLAGS) = INITIAL_MODES;
	*a_word(LM_AVAR_SELF) = w(0, LM_DTP_INSTANCE, INST_AT);
	*a_word(LM_AVAR_SELF_MAPPING_TABLE) = w(0, LM_DTP_ARRAY_POINTER, MAP_AT);
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

static void
setup(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	setup_store();
}

/* Runs one instruction; returns why it stopped. */
static lm_run_t
run1(uint16_t first, uint16_t second)
{
	code(first, second);
	return lm_run(&vm, 1);
}

/* Instruction encodings, as test_decode.c builds them. */
static uint16_t
main_op(unsigned op, unsigned dest, unsigned reg, unsigned offset)
{
	return (uint16_t)((dest << 14) | (op << 9) | (reg << 6) | offset);
}

static uint16_t
nd3(unsigned sub, unsigned reg, unsigned offset)
{
	return (uint16_t)((sub << 13) | (11u << 9) | (reg << 6) | offset);
}

#define MOVE(dest, reg, offset) main_op(2, (dest), (reg), (offset))
#define MOVEM(reg, offset) nd3(6, (reg), (offset))
#define POP(reg, offset) nd3(7, (reg), (offset))

enum { D_IGNORE, D_PDL, D_RETURN, D_LAST };

/* The instruction completed: one count, pc past its first halfword. */
static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.budget == 0 && vm.state.stop.reason == LM_STOP_BUDGET;
}

/* It stopped with `reason`, the report naming the instruction. */
static bool
stopped(lm_run_t reason)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && vm.state.icount == 0 && s->pc == CODE_PC &&
	    s->fef == vm.state.fef && same(s->band, "LOD9") && s->what != NULL;
}

/* It trapped: the stop stands for guest trap `name`, pc past it. */
static bool
trapped(const char *name)
{
	return stopped(LM_STOP_UNIMPLEMENTED) && same(vm.state.stop.trap, name) &&
	    vm.state.pc == CODE_PC + 1;
}

LM_TEST(interp_e1_fef_operand_follows_the_value_cell_forward)
{
	setup();
	poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, EVCP_AT));
	poke(EVCP_AT, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYMBOL_AT));
	LM_CHECK(run1(MOVE(D_IGNORE, 0, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed());
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, SYMBOL_AT));
	LM_CHECK(vm.state.sp == SP);
}

LM_TEST(interp_fef_operand_takes_the_whole_nine_bit_index_from_the_frame)
{
	setup();
	/* Register 3, offset 7: index 307, from the word at ap, not fef. */
	poke(AP, w(0, LM_DTP_FEF_POINTER, EVCP_AT - 0307));
	poke(EVCP_AT, FIX(42));
	LM_CHECK(run1(MOVE(D_IGNORE, 3, 7), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(42));
}

LM_TEST(interp_e2_unbound_special_pushes_the_trap_words_and_traps)
{
	setup();
	poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, EVCP_AT));
	poke(EVCP_AT, w(0, LM_DTP_NULL, 0300077));
	LM_CHECK(run1(MOVE(D_PDL, 0, 012), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP"));
	LM_CHECK(vm.state.sp == SP + 2 && vm.state.t == FIX(1));
	LM_CHECK(peek(SP + 1) == FIX(0300077));
	LM_CHECK(peek(SP + 2) == FIX(LM_DTP_NULL));
	LM_CHECK(vm.state.stop.has_mem && vm.state.stop.address == EVCP_AT);
	LM_CHECK(same(vm.state.stop.row, "QIMOVE MOVE"));
}

LM_TEST(interp_typed_read_halts_on_a_gc_forward)
{
	setup();
	poke(FEF_AT + 012, w(0, LM_DTP_GC_FORWARD, EVCP_AT));
	LM_CHECK(run1(MOVE(D_IGNORE, 0, 012), 0) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT) && vm.state.stop.has_mem);
	LM_CHECK(vm.state.stop.mem.status == LM_MEM_HALT);
}

LM_TEST(interp_fef_address_past_the_pointer_stops)
{
	setup();
	poke(AP, w(0, LM_DTP_FEF_POINTER, LM_Q_POINTER_MASK));
	LM_CHECK(run1(MOVE(D_IGNORE, 0, 012), 0) == LM_STOP_FAULT);
	LM_CHECK(stopped(LM_STOP_FAULT) && vm.state.t == FIX(1));
}

LM_TEST(interp_e3_qaqt_reads_the_constants_area)
{
	setup();
	poke(CONSTS + 5, w(LM_CDR_NIL, LM_DTP_FIX, 0));
	LM_CHECK(run1(MOVE(D_PDL, 4, 5), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(0));
	LM_CHECK(vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 0));
}

LM_TEST(interp_qaqt_without_the_constants_origin_stops)
{
	setup();
	vm.constants_known = false;
	LM_CHECK(run1(MOVE(D_PDL, 4, 5), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.sp == SP && vm.state.t == FIX(1));
}

LM_TEST(interp_e4_local_adds_the_local_block_origin)
{
	setup();
	poke(AP + 5, w(LM_CDR_NIL, LM_DTP_LIST, 0123456));
	LM_CHECK(run1(MOVE(D_PDL, 5, 2), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == w(0, LM_DTP_LIST, 0123456));
	LM_CHECK(vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_LIST, 0123456));
}

LM_TEST(interp_local_before_the_first_entry_or_return_stops)
{
	setup();
	vm.localp_known = false;
	LM_CHECK(run1(MOVE(D_IGNORE, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.t == FIX(1));
	LM_CHECK(vm.state.stop.what != NULL && strstr(vm.state.stop.what,
	    "before the first frame is entered or returns") != NULL);
}

LM_TEST(interp_e5_arg_starts_after_the_frame_pointer)
{
	setup();
	poke(AP + LM_LP_FIRST_ARGUMENT, w(LM_CDR_NEXT, LM_DTP_FIX, 3));
	LM_CHECK(run1(MOVE(D_IGNORE, 6, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(3) && vm.state.sp == SP);
}

LM_TEST(interp_pdl_operand_above_sp_stops)
{
	setup();
	/* ARG|10 is 5011, one above sp. */
	LM_CHECK(run1(MOVE(D_IGNORE, 6, 010), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.address == SP + 1);
	LM_CHECK(vm.state.t == FIX(1));
	/* ARG|7 is sp itself. */
	setup();
	LM_CHECK(run1(MOVE(D_IGNORE, 6, 7), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == FIX(7));
}

LM_TEST(interp_pdl_operand_below_the_origin_stops)
{
	setup();
	/* The entry state at ap - 1 is below the PDL. */
	vm.pdl_origin = AP;
	LM_CHECK(run1(MOVE(D_IGNORE, 5, 0), 0) == LM_STOP_FAULT);
	LM_CHECK(stopped(LM_STOP_FAULT));
}

LM_TEST(interp_e6_pdl_pop_pops_in_the_fetch)
{
	setup();
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 077), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(7) && vm.state.sp == SP - 1);
}

LM_TEST(interp_e7_pop_then_push_leaves_sp_unchanged)
{
	setup();
	LM_CHECK(run1(MOVE(D_PDL, 7, 077), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(7) && vm.state.sp == SP);
	LM_CHECK(peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
}

LM_TEST(interp_pop_of_an_empty_pdl_stops)
{
	setup();
	/* One word on the PDL, which is also the frame; the second pop stops. */
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	code(MOVE(D_IGNORE, 7, 077), MOVE(D_IGNORE, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_FAULT);
	LM_CHECK(vm.state.icount == 1 && vm.state.stop.pc == CODE_PC + 1);
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.address == SP - 1);
	LM_CHECK(vm.state.t == FIX(7));
}

/* The limit is exclusive: the two words need sp + 2 below it. */
LM_TEST(interp_transport_trap_without_room_for_its_words_stops_before_pushing)
{
	for (uint32_t room = 1; room <= 2; room++) {
		setup();
		vm.pdl_limit = SP + room;
		poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER,
		    EVCP_AT));
		poke(EVCP_AT, w(0, LM_DTP_NULL, 0300077));
		LM_CHECK(run1(MOVE(D_IGNORE, 0, 012), 0) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) &&
		    vm.state.stop.trap == NULL);
		LM_CHECK(vm.state.sp == SP && vm.state.t == FIX(1));
	}
}

LM_TEST(interp_extended_address_in_the_last_halfword_traps)
{
	setup();
	/* The odd half of the FEF's last word, PC 77; there is no PC 100. */
	poke(FEF_AT + FEF_WORDS - 1, (lm_q_t)MOVE(D_PDL, 7, 076) << 16 | 1u);
	vm.state.pc = 2 * FEF_WORDS - 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(same(vm.state.stop.trap, "ILLEGAL-INSTRUCTION"));
	LM_CHECK(vm.state.pc == 2 * FEF_WORDS && vm.state.stop.op.ext == 0);
}

LM_TEST(interp_one_word_store_to_register_7_stops)
{
	setup();
	LM_CHECK(run1(MOVEM(7, 072), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.sp == SP && vm.state.t == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
}

/* pdl_limit is A-QLPDLH, the first address past the PDL (state contract 3). */
LM_TEST(interp_push_at_the_pdl_limit_stops)
{
	setup();
	vm.pdl_limit = SP + 1;
	LM_CHECK(run1(MOVE(D_PDL, 6, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP);
	LM_CHECK(vm.state.stop.address == SP + 1);
}

LM_TEST(interp_e8_self_reads_the_instance_slot)
{
	setup();
	poke(INST_AT + 5, FIX(011));
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 4), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(011));
}

LM_TEST(interp_e9_self_not_an_instance_traps)
{
	setup();
	*a_word(LM_AVAR_SELF) = w(0, LM_DTP_SYMBOL, SYMBOL_AT);
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 4), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("SELF-NOT-INSTANCE"));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, 0) && vm.state.sp == SP);
}

LM_TEST(interp_self_with_a_cdr_code_is_not_an_instance)
{
	setup();
	*a_word(LM_AVAR_SELF) = w(LM_CDR_NEXT, LM_DTP_INSTANCE, INST_AT);
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 4), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("SELF-NOT-INSTANCE"));
	LM_CHECK(vm.state.t == w(LM_CDR_NEXT, LM_DTP_INSTANCE, 0));
}

LM_TEST(interp_self_unbound_slot_traps_with_t_the_self_word)
{
	setup();
	poke(INST_AT + 5, w(0, LM_DTP_NULL, INST_AT));
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 4), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP"));
	LM_CHECK(vm.state.t == w(0, LM_DTP_INSTANCE, 0) && vm.state.sp == SP + 2);
}

LM_TEST(interp_e10_self_map_reads_the_odd_half_for_an_odd_offset)
{
	setup();
	poke(MAP_AT + 1 + 021, (5u << 16) | 2u);
	poke(INST_AT + 1 + 5, FIX(2));
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 043), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(2));
	/* Offset 42 takes the even half, slot 2. */
	setup();
	poke(MAP_AT + 1 + 021, (5u << 16) | 2u);
	poke(INST_AT + 1 + 2, FIX(3));
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 042), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(3));
}

LM_TEST(interp_self_map_unbound_slot_traps_with_t_the_half_offset)
{
	setup();
	poke(MAP_AT + 1 + 021, (5u << 16) | 2u);
	poke(INST_AT + 1 + 5, w(0, LM_DTP_NULL, INST_AT));
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 043), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP") && vm.state.t == 021);
}

LM_TEST(interp_e11_undefined_offset_traps_illegal_instruction)
{
	setup();
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 072), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ILLEGAL-INSTRUCTION"));
	LM_CHECK(vm.state.t == w(0, LM_DTP_INSTANCE, 0) && vm.state.sp == SP);
	/* The SELF check comes first. */
	setup();
	*a_word(LM_AVAR_SELF) = FIX(5);
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 072), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("SELF-NOT-INSTANCE") && vm.state.t == FIX(0));
}

LM_TEST(interp_e12_extended_address_traps_past_the_first_halfword)
{
	setup();
	/* MOVE D-PDL, displacement 776; the second halfword names LOCAL 100. */
	LM_CHECK(run1(MOVE(D_PDL, 7, 076), (uint16_t)((5u << 6) | (1u << 9))) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ILLEGAL-INSTRUCTION") && vm.state.stop.op.len == 2);
	LM_CHECK(vm.state.t == w(0, LM_DTP_INSTANCE, 0) && vm.state.sp == SP);
}

LM_TEST(interp_e13_d_return_hands_t_to_the_return)
{
	setup();
	poke(AP + 3, FIX(5));
	/* The frame's call state is 0, so the return stops at 14.8 step 7. */
	LM_CHECK(run1(MOVE(D_RETURN, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.stop.what != NULL && strstr(vm.state.stop.what, "S3.7") != NULL);
	LM_CHECK(vm.state.t == FIX(5) && vm.state.sp == AP - 4);
}

LM_TEST(interp_e14_d_last_pushes_then_activates)
{
	setup();
	vm.state.ipmark = 05006;
	poke(AP + 2, FIX(4));
	poke(05006, w(0, LM_DTP_SELECT_METHOD, 0));
	/* The block's function is a select-method, so the activation stops
	 * before the leave (a later S3.5 part, callee contract 7). */
	LM_CHECK(run1(MOVE(D_LAST, 6, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.t == FIX(4));
	LM_CHECK(vm.state.stop.address == LM_DTP_SELECT_METHOD);
	LM_CHECK(vm.state.sp == SP + 1 && peek(SP + 1) == w(LM_CDR_NIL, LM_DTP_FIX, 4));
	LM_CHECK(vm.state.ipmark == 05006 && vm.state.ap == AP);
}

LM_TEST(interp_e16_movem_stores_the_whole_word_without_popping)
{
	setup();
	LM_CHECK(run1(MOVEM(5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP);
	LM_CHECK(peek(AP + 3) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
	LM_CHECK(vm.state.t == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
}

LM_TEST(interp_movem_to_an_argument)
{
	setup();
	LM_CHECK(run1(MOVEM(6, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(AP + 2) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
}

LM_TEST(interp_e17_pop_to_a_special_keeps_the_target_cdr_code)
{
	setup();
	poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, EVCP_AT));
	poke(EVCP_AT, w(LM_CDR_NIL, LM_DTP_NULL, 0300077));
	LM_CHECK(run1(POP(0, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(peek(EVCP_AT) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
	LM_CHECK(vm.state.t == FIX(7));
}

LM_TEST(interp_store_to_register_4_or_7_stops_after_the_pop)
{
	setup();
	LM_CHECK(run1(MOVEM(4, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP);
	LM_CHECK(same(vm.state.stop.row, "QIND3 MOVEM"));
	setup();
	LM_CHECK(run1(POP(7, 4), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
	/* An extended store is register 7's. */
	setup();
	LM_CHECK(run1(POP(7, 076), (uint16_t)(5u << 6)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && peek(AP + 3) == 0);
}

LM_TEST(interp_store_above_sp_stops)
{
	setup();
	LM_CHECK(run1(POP(6, 7), 0) == LM_STOP_UNIMPLEMENTED);
	/* The pop made 5010 non-state, so ARG|7 is above sp. */
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.stop.address == SP);
}

LM_TEST(interp_operation_without_handler_stops_unchanged)
{
	setup();
	/* ND4 sub-opcode 7 has no handler. */
	LM_CHECK(run1((uint16_t)((7u << 13) | (14u << 9) | (5u << 6) | 1u), 0) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.pc == CODE_PC);
	LM_CHECK(vm.state.stop.row == NULL && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.stop.op.len == 1);
	LM_CHECK(vm.state.t == FIX(1) && vm.state.sp == SP);
}

LM_TEST(interp_invalid_encoding_stops)
{
	setup();
	/* Opcode 15, on which the microcode's opcode dispatch traps. */
	LM_CHECK(run1(main_op(15, D_PDL, 0, 077), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED));
	LM_CHECK(vm.state.stop.op.status == LM_OP_INVALID && vm.state.pc == CODE_PC);
}

LM_TEST(interp_budget_counts_completed_instructions)
{
	setup();
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_BUDGET && vm.state.pc == CODE_PC);
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.icount == 2 && vm.state.pc == CODE_PC + 2);
	LM_CHECK(vm.state.sp == SP + 1 && vm.state.t == FIX(3));
}

/*
 * Deterministic time (docs/lockstep.md 4): each completed instruction
 * advances vtime by one microsecond; without it (next_tick 0) vtime stays.
 */
LM_TEST(interp_deterministic_time_advances_one_microsecond_per_instruction)
{
	setup();
	vm.state.vtime = 100;
	vm.state.next_tick = 200;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.icount == 2 && vm.state.vtime == 102);
	setup();
	vm.state.vtime = 0;
	vm.state.next_tick = 0;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_BUDGET && vm.state.vtime == 0);
}

/* An event source with one event, due once icount reaches `at`. */
static uint64_t event_at;

static bool
one_event(void *ctx, uint64_t index, lm_event_t *ev)
{
	(void)ctx;
	*ev = (lm_event_t){.count = event_at, .kind = LM_EVENT_OTHER,
	    .what = "a replayed key event names a key, and no key table "
	    "translates names to codes (S3.4)"};
	return index == 0;
}

static const lm_events_t one_event_source = {.next = one_event};

/*
 * A replayed event no device takes, due at a boundary (its count at most
 * icount): the run stops UNIMPLEMENTED there, naming the event, after the
 * instruction that reached the boundary is counted, and a run started
 * with one due runs nothing.
 */
LM_TEST(interp_a_due_replayed_event_stops_at_its_boundary)
{
	setup();
	vm.state.vtime = 100;
	vm.state.next_tick = 200;
	vm.events = &one_event_source;
	event_at = vm.state.icount + 1;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.icount == event_at && vm.state.pc == CODE_PC + 1);
	LM_CHECK(vm.state.stop.what != NULL &&
	    strstr(vm.state.stop.what, "key event") != NULL);
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED &&
	    vm.state.icount == event_at);
	/* An event not yet due lets the run go on. */
	setup();
	vm.state.next_tick = 200;
	vm.events = &one_event_source;
	event_at = vm.state.icount + 5;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_BUDGET);
}

/*
 * A tick due at the new boundary is delivered there (device contract
 * section 4): with the TV's frame interrupt disabled it only moves
 * next_tick to the next multiple of 16667 above vtime, and the run goes
 * on. The interval timer due at the new boundary has no device to take
 * it: the run stops UNIMPLEMENTED after the instruction is counted,
 * naming the boundary's pc, and no time field is adjusted.
 */
LM_TEST(interp_a_due_tick_is_delivered_and_a_due_timer_stops)
{
	setup();
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	lm_devices_power_on();
	vm.state.vtime = 199;
	vm.state.next_tick = 200;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.icount == 2 && vm.state.vtime == 201 &&
	    vm.state.next_tick == 16667 && vm.state.pc == CODE_PC + 2);
	lm_devices_detach();
	setup();
	vm.state.vtime = 150;
	vm.state.next_tick = 200;
	vm.state.timer_due = 151;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.icount == 1 && vm.state.vtime == 151 &&
	    vm.state.timer_due == 151);
	LM_CHECK(vm.state.stop.what != NULL &&
	    strstr(vm.state.stop.what, "timer") != NULL);
	/* Without deterministic time nothing is due. */
	setup();
	vm.state.vtime = 0;
	vm.state.next_tick = 0;
	vm.state.timer_due = 1;
	poke(AP + 1, FIX(3));
	code(MOVE(D_PDL, 6, 0), MOVE(D_PDL, 7, 077));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_BUDGET);
}

LM_TEST(interp_running_function_must_be_a_fef)
{
	setup();
	vm.state.fef = w(0, LM_DTP_FIX, FEF_AT);
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT && vm.state.stop.op.len == 0);
	setup();
	poke(FEF_AT, FIX(0));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.pc = 2;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.pc = 2 * FEF_WORDS;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT && vm.state.stop.has_mem);
	LM_CHECK(vm.state.stop.mem.status == LM_MEM_CODE_BOUND);
}

LM_TEST(interp_state_out_of_range_faults)
{
	setup();
	vm.state.sp = vm.pdl_limit + 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT && vm.state.icount == 0);
	setup();
	vm.state.sp = vm.pdl_limit;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT && vm.state.icount == 0);
	setup();
	vm.pdl_origin = 0;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.ap = LM_Q_POINTER_MASK + 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.ap = vm.pdl_origin - 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.ipmark = SP + 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	/* A PDL in the direct windows would reach device registers. */
	setup();
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = vm.state.sp =
	    LM_WINDOW_BASE + 040;
	vm.pdl_limit = LM_WINDOW_BASE + 0100;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
}

LM_TEST(interp_running_function_in_a_window_faults)
{
	setup();
	vm.state.fef = w(0, LM_DTP_FEF_POINTER, LM_WINDOW_BASE);
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT && !vm.state.stop.has_mem);
}

LM_TEST(interp_stop_names_are_distinct)
{
	LM_CHECK(same(lm_run_name(LM_STOP_BUDGET), "BUDGET"));
	LM_CHECK(same(lm_run_name(LM_STOP_FAULT), "FAULT"));
	LM_CHECK(same(lm_run_name((lm_run_t)99), "?"));
}

/* Each handler's row is a catalog row, selected by the same encoding. */
typedef struct catalog_row {
	const char *id;
	unsigned    opcode;
	const char *kind;
	unsigned    value;
} catalog_row_t;

#define ROW(id, opcode, kind, value, position, size, below) \
	{(id), (opcode), #kind, (value)},
static const catalog_row_t catalog_rows[] = { LM_CATALOG_ROWS(ROW) };
#undef ROW

LM_TEST(interp_handlers_match_their_catalog_rows)
{
	size_t n = 0;

	for (const lm_handler_info_t *h; (h = lm_handler_info(n)) != NULL; n++) {
		bool found = false;

		for (size_t r = 0; r < sizeof(catalog_rows) / sizeof(catalog_rows[0]); r++) {
			const catalog_row_t *row = &catalog_rows[r];

			if (!same(row->id, h->row))
				continue;
			found = true;
			LM_CHECK(row->opcode == h->opcode);
			/* A MISC key below 128 is an old AREFI form's bits 4-6. */
			LM_CHECK(h->sub_or_misc < 0 ? same(row->kind, "OPCODE") :
			    same(row->kind, h->form == LM_FORM_MISC ?
			    (h->sub_or_misc < 128 ? "DISP_FIELD" : "MISC") :
			    h->form == LM_FORM_AREFI ? "REG" : "SUBOP") &&
			    row->value == (unsigned)h->sub_or_misc);
		}
		LM_CHECK(found);
	}
	LM_CHECK(n == 230);
}

/*
 * Branches (section 11). A branch halfword is sub * 20000 + 14000 + D
 * (11.7). The examples' PCs that do not fit the 40-word FEF of setup()
 * run in a FEF of BIG_WORDS words, which reaches into the next page.
 */
#define BIG_WORDS 01000u
#define NEXT_PAGE ((FEF_AT >> LM_PAGE_BITS) + 1u)

enum { BR, BR_NIL, BR_NOT_NIL, BR_NIL_POP, BR_NOT_NIL_POP, BR_ATOM,
    BR_NOT_ATOM, BR_ILL_7 };

static uint16_t
br(unsigned sub, unsigned d)
{
	return (uint16_t)((sub << 13) | (12u << 9) | d);
}

/* Puts halfword hw at pc of the running FEF. */
static void
half(uint32_t pc, uint16_t hw)
{
	lm_vaddr_t va = FEF_AT + pc / 2;
	unsigned shift = (pc & 1u) * 16u;
	lm_q_t q = peek(va);

	poke(va, (q & ~((lm_q_t)0xffffu << shift)) | ((lm_q_t)hw << shift));
}

/* Makes the running FEF BIG_WORDS long (limit PC 2000), its second page resident. */
static void
big_fef(void)
{
	LM_CHECK(test_pht_map(NEXT_PAGE, 9, LM_XLATE_READ_WRITE, 0));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(BIG_WORDS));
	poke(FEF_AT + BIG_WORDS - 1, 0xffffffffu);
}

/* Runs the branch halfwords at pc for one instruction. */
static lm_run_t
run_at(uint32_t pc, uint16_t first, uint16_t second)
{
	half(pc, first);
	half(pc + 1, second);
	vm.state.pc = pc;
	return lm_run(&vm, 1);
}

/* One instruction completed at pc; t and sp as the frame left them. */
static bool
went(uint32_t pc)
{
	return vm.state.icount == 1 && vm.state.pc == pc &&
	    vm.state.stop.reason == LM_STOP_BUDGET && vm.state.t == FIX(1) &&
	    vm.state.sp == SP;
}

/* It stopped at the branch at p, with pc, sp and t as it found them. */
static bool
stopped_at(uint32_t p, lm_run_t reason, lm_q_t t)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && vm.state.icount == 0 && s->pc == p &&
	    vm.state.pc == p + 1 && vm.state.sp == SP && vm.state.t == t &&
	    s->what != NULL && s->fef == vm.state.fef;
}

LM_TEST(interp_b1_br_short_forward)
{
	setup();
	LM_CHECK(run1(br(BR, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(went(CODE_PC + 1 + 012));
}

LM_TEST(interp_b2_br_nil_taken_ignores_the_cdr_code)
{
	setup();
	vm.state.t = NIL;
	LM_CHECK(run1(br(BR_NIL, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 013 && vm.state.t == NIL);
	setup();
	vm.state.t = w(LM_CDR_NIL, LM_DTP_SYMBOL, SYMBOL_AT);
	LM_CHECK(run1(br(BR_NIL, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 013);
	LM_CHECK(vm.state.t == w(LM_CDR_NIL, LM_DTP_SYMBOL, SYMBOL_AT));
}

LM_TEST(interp_b3_br_nil_not_taken)
{
	setup();
	vm.state.t = FIX(0);
	LM_CHECK(run1(br(BR_NIL, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 1 && vm.state.sp == SP);
	/* NIL's pointer with another data type is not NIL. */
	setup();
	vm.state.t = w(0, LM_DTP_LIST, SYMBOL_AT);
	LM_CHECK(run1(br(BR_NIL, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 1);
}

LM_TEST(interp_br_not_nil_is_taken_unless_t_is_nil)
{
	setup();
	LM_CHECK(run1(br(BR_NOT_NIL, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(went(CODE_PC + 013));
	setup();
	vm.state.t = NIL;
	LM_CHECK(run1(br(BR_NOT_NIL, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 1 && vm.state.sp == SP);
}

LM_TEST(interp_b4_br_nil_pop_pops_only_when_not_taken)
{
	setup();
	vm.state.t = FIX(3);
	LM_CHECK(run1(br(BR_NIL_POP, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 1 && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == FIX(3) && peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
	setup();
	vm.state.t = NIL;
	LM_CHECK(run1(br(BR_NIL_POP, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 013 && vm.state.sp == SP);
}

LM_TEST(interp_b5_br_not_nil_pop_pops_only_when_not_taken)
{
	setup();
	vm.state.t = FIX(3);
	LM_CHECK(run1(br(BR_NOT_NIL_POP, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 013 && vm.state.sp == SP);
	setup();
	vm.state.t = NIL;
	LM_CHECK(run1(br(BR_NOT_NIL_POP, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 1 && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == NIL);
}

LM_TEST(interp_branch_pop_below_the_pdl_origin_stops)
{
	setup();
	/* One word on the PDL: the first pop takes it, the second stops. */
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	vm.state.t = FIX(3);
	/* A short BR-NIL-POP, then a long one, both not taken. */
	code(br(BR_NIL_POP, 012), br(BR_NIL_POP, 0777));
	half(CODE_PC + 2, 3);
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_FAULT && vm.state.icount == 1);
	LM_CHECK(vm.state.stop.pc == CODE_PC + 1 && vm.state.pc == CODE_PC + 2);
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.address == SP - 1);
	LM_CHECK(vm.state.stop.op.len == 2 && vm.state.t == FIX(3));
	LM_CHECK(vm.state.stop.op.ext == 3 && vm.state.stop.op.branch_target == 5);
	LM_CHECK(same(vm.state.stop.row, "QIBRN BR-NIL-POP"));
}

LM_TEST(interp_b6_br_short_backward)
{
	setup();
	LM_CHECK(run_at(072, br(BR, 0770), 0) == LM_STOP_BUDGET);
	LM_CHECK(went(072 + 1 - 010));
}

LM_TEST(interp_b7_displacement_400_follows_the_microcode)
{
	setup();
	big_fef();
	LM_CHECK(run_at(0600, br(BR, 0400), 0) == LM_STOP_BUDGET);
	LM_CHECK(went(0201));
}

LM_TEST(interp_b8_long_branch_taken)
{
	setup();
	big_fef();
	LM_CHECK(run_at(01000, br(BR, 0777), 0177400) == LM_STOP_BUDGET);
	LM_CHECK(went(0402));
}

LM_TEST(interp_b9_long_branch_not_taken_skips_the_second_halfword)
{
	setup();
	big_fef();
	vm.state.t = FIX(3);
	LM_CHECK(run_at(01000, br(BR_NIL_POP, 0777), 0600) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == 01002 && vm.state.sp == SP - 1);
	setup();
	big_fef();
	vm.state.t = NIL;
	LM_CHECK(run_at(01000, br(BR_NIL_POP, 0777), 0600) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == 01602 && vm.state.sp == SP);
	setup();
	big_fef();
	vm.state.t = FIX(3);
	LM_CHECK(run_at(01000, br(BR_NIL, 0777), 0600) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == 01002 && vm.state.sp == SP);
}

LM_TEST(interp_b10_br_atom_tests_the_data_type)
{
	setup();
	vm.state.t = w(0, LM_DTP_LIST, 0123456);
	LM_CHECK(run1(br(BR_ATOM, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 1);
	setup();
	vm.state.t = FIX(5);
	LM_CHECK(run1(br(BR_ATOM, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == CODE_PC + 013);
	setup();
	vm.state.t = w(0, LM_DTP_NULL, 0300077);
	LM_CHECK(run1(br(BR_ATOM, 012), 0) == LM_STOP_HALT);
	LM_CHECK(stopped_at(CODE_PC, LM_STOP_HALT, w(0, LM_DTP_NULL, 0300077)));
	LM_CHECK(same(vm.state.stop.row, "QIBRN BR-ATOM"));
}

/* Every data type code: atoms branch, DTP-LIST does not, the rest halt. */
LM_TEST(interp_atom_branches_halt_on_every_type_the_dispatch_does)
{
	static const unsigned atoms[] = {
		LM_DTP_SYMBOL, LM_DTP_FIX, LM_DTP_EXTENDED_NUMBER, LM_DTP_LOCATIVE,
		LM_DTP_U_ENTRY, LM_DTP_FEF_POINTER, LM_DTP_ARRAY_POINTER,
		LM_DTP_STACK_GROUP, LM_DTP_CLOSURE, LM_DTP_SMALL_FLONUM,
		LM_DTP_SELECT_METHOD, LM_DTP_INSTANCE, LM_DTP_ENTITY,
		LM_DTP_STACK_CLOSURE, LM_DTP_CHARACTER,
	};

	for (unsigned type = 0; type < 32; type++) {
		bool atom = false;

		for (size_t i = 0; i < sizeof(atoms) / sizeof(atoms[0]); i++)
			atom = atom || atoms[i] == type;
		for (unsigned sub = BR_ATOM; sub <= BR_NOT_ATOM; sub++) {
			lm_q_t t = w(LM_CDR_NEXT, type, 0123);
			lm_run_t r;

			setup();
			vm.state.t = t;
			r = run1(br(sub, 012), 0);
			if (atom || type == LM_DTP_LIST) {
				bool taken = atom == (sub == BR_ATOM);

				LM_CHECK(r == LM_STOP_BUDGET && vm.state.t == t);
				LM_CHECK(vm.state.pc == CODE_PC + (taken ? 013u : 1u));
			} else {
				LM_CHECK(r == LM_STOP_HALT);
				LM_CHECK(stopped_at(CODE_PC, LM_STOP_HALT, t));
			}
		}
	}
}

LM_TEST(interp_b11_taken_target_outside_the_code_stops)
{
	/* At or past the limit PC 100. */
	setup();
	LM_CHECK(run_at(070, br(BR, 010), 0) == LM_STOP_FAULT);
	LM_CHECK(stopped_at(070, LM_STOP_FAULT, FIX(1)));
	LM_CHECK(vm.state.stop.address == 0101);
	setup();
	LM_CHECK(run_at(070, br(BR, 07), 0) == LM_STOP_FAULT);
	LM_CHECK(stopped_at(070, LM_STOP_FAULT, FIX(1)));
	LM_CHECK(vm.state.stop.address == 0100);
	/* The last halfword of the code is a legal target. */
	setup();
	LM_CHECK(run_at(070, br(BR, 06), 0) == LM_STOP_BUDGET);
	LM_CHECK(went(077));
	/* Below the start PC 60, in the FEF's header. */
	setup();
	LM_CHECK(run1(br(BR, 0776), 0) == LM_STOP_FAULT);
	LM_CHECK(stopped_at(CODE_PC, LM_STOP_FAULT, FIX(1)));
	LM_CHECK(vm.state.stop.address == CODE_PC - 1);
	/* Negative, from a long displacement; the report's op carries it. */
	setup();
	LM_CHECK(run1(br(BR, 0777), 0100000) == LM_STOP_FAULT);
	LM_CHECK(stopped_at(CODE_PC, LM_STOP_FAULT, FIX(1)));
	LM_CHECK(vm.state.stop.address == 0);
	LM_CHECK(vm.state.stop.op.branch_target == 2 - 0100000);
	/* A not-taken branch does not check its target. */
	setup();
	vm.state.t = FIX(0);
	LM_CHECK(run_at(070, br(BR_NIL, 010), 0) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == 071);
}

LM_TEST(interp_branch_to_itself_runs_until_the_budget)
{
	setup();
	code(br(BR, 0777), 0177776);
	LM_CHECK(lm_run(&vm, 5) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.icount == 5 && vm.state.pc == CODE_PC);
	LM_CHECK(vm.state.budget == 0 && vm.state.sp == SP);
}

LM_TEST(interp_long_branch_second_halfword_past_the_limit_stops)
{
	setup();
	LM_CHECK(run_at(077, br(BR, 0777), 0) == LM_STOP_FAULT);
	LM_CHECK(stopped_at(077, LM_STOP_FAULT, FIX(1)));
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_CODE_BOUND);
}

/* 11.3: BR-ILL-7, the atom halt, the second halfword, then the pop. */
LM_TEST(interp_competing_branch_stops_come_in_the_microcode_order)
{
	/* BR-ILL-7 with D = 777, its second halfword past the limit. */
	setup();
	LM_CHECK(run_at(077, br(BR_ILL_7, 0777), 0) == LM_STOP_HALT);
	LM_CHECK(stopped_at(077, LM_STOP_HALT, FIX(1)) &&
	    !vm.state.stop.has_mem);
	/* The atom halt before the second halfword past the limit. */
	setup();
	vm.state.t = w(0, LM_DTP_TRAP, 0);
	LM_CHECK(run_at(077, br(BR_NOT_ATOM, 0777), 0) == LM_STOP_HALT);
	LM_CHECK(stopped_at(077, LM_STOP_HALT, w(0, LM_DTP_TRAP, 0)) &&
	    !vm.state.stop.has_mem);
	/* The second halfword past the limit before the pop of an empty PDL. */
	setup();
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	vm.state.t = FIX(3);
	half(076, br(BR_NIL_POP, 012));
	half(077, br(BR_NIL_POP, 0777));
	vm.state.pc = 076;
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_FAULT && vm.state.icount == 1);
	LM_CHECK(vm.state.stop.pc == 077);
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_CODE_BOUND);
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.pc == 0100);
}

LM_TEST(interp_b13_br_ill_7_halts_unchanged)
{
	setup();
	LM_CHECK(run1(br(BR_ILL_7, 012), 0) == LM_STOP_HALT);
	LM_CHECK(stopped_at(CODE_PC, LM_STOP_HALT, FIX(1)));
	LM_CHECK(vm.state.stop.op.raw == br(BR_ILL_7, 012));
	LM_CHECK(vm.state.stop.op.status == LM_OP_INVALID);
	LM_CHECK(same(vm.state.stop.row, "QIBRN BR-ILL-7"));
}

LM_TEST(interp_nil_test_without_nil_stops)
{
	setup();
	vm.nil_known = false;
	LM_CHECK(run1(br(BR_NIL_POP, 012), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at(CODE_PC, LM_STOP_UNIMPLEMENTED, FIX(1)));
}

LM_TEST(interp_branch_target_on_the_next_code_page)
{
	setup();
	big_fef();
	poke(AP + 1, FIX(3));
	/* BR at 60 to 1000, the first halfword of the FEF's second page. */
	half(01000, MOVE(D_PDL, 6, 0));
	LM_CHECK(run_at(CODE_PC, br(BR, 0777), 01000 - CODE_PC - 2) ==
	    LM_STOP_BUDGET);
	LM_CHECK(went(01000));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.pc == 01001 && vm.state.sp == SP + 1);
	LM_CHECK(vm.state.t == FIX(3));
}

/* B12: the second halfword on a page that is not resident. */
LM_TEST(interp_b12_second_halfword_page_fault_changes_nothing)
{
	setup();
	/* Three pages long; the last, which lm_fef_open reads, resident. */
	LM_CHECK(test_pht_map(NEXT_PAGE + 1, 10, LM_XLATE_READ_WRITE, 0));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(3 * BIG_WORDS / 2));
	poke(FEF_AT + 3 * BIG_WORDS / 2 - 1, 0xffffffffu);
	half(0777, br(BR, 0777));
	vm.state.pc = 0777;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at(0777, LM_STOP_UNIMPLEMENTED, FIX(1)));
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_PAGE_FAULT);
	/* The pager brings the page in; the branch runs again from its PC. */
	LM_CHECK(test_pht_map(NEXT_PAGE, 9, LM_XLATE_READ_WRITE, 0));
	half(01000, (uint16_t)(0100 - 0777 - 2));
	vm.state.pc = 0777;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(went(0100));
}

/*
 * The fetch the boundary follows (docs/lockstep.md 3): a MOVE at 777, the
 * last halfword of the FEF's first page, then the next instruction at
 * 1000, on a page that is not resident.
 */
static void
next_instruction_on_a_missing_page(void)
{
	setup();
	/* Three pages long; the last, which lm_fef_open reads, resident. */
	LM_CHECK(test_pht_map(NEXT_PAGE + 1, 10, LM_XLATE_READ_WRITE, 0));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(3 * BIG_WORDS / 2));
	poke(FEF_AT + 3 * BIG_WORDS / 2 - 1, 0xffffffffu);
	poke(AP + 1, FIX(3));
	half(0777, MOVE(D_PDL, 6, 0));
	vm.state.pc = 0777;
}

/* A pager that maps the next page to frame 9 and counts its calls. */
static unsigned fetch_pager_calls;

static lm_mem_status_t
fetch_pager_fault(void *ctx, const lm_mem_fault_t *f, bool *written)
{
	(void)ctx;
	fetch_pager_calls++;
	*written = false;
	if (f->page != NEXT_PAGE || f->write)
		return LM_MEM_UNIMPLEMENTED;
	return test_pht_map(NEXT_PAGE, 9, LM_XLATE_READ_WRITE, 0) ?
	    LM_MEM_OK : LM_MEM_BAD_TABLE;
}

static lm_mem_status_t
fetch_pager_map_bits(void *ctx, uint32_t page, uint32_t *flags)
{
	(void)ctx;
	(void)page;
	*flags = 0;
	return LM_MEM_UNIMPLEMENTED;
}

/*
 * lm_run returns at a boundary only after the fetch of its instruction:
 * the pager brings the page in, so the boundary record's peek of the
 * instruction finds it resident.
 */
LM_TEST(interp_boundary_follows_the_fetch_that_pages_the_instruction_in)
{
	lm_q_t word;

	next_instruction_on_a_missing_page();
	LM_CHECK(lm_mem_peek(FEF_AT + 0400, &word) == LM_MEM_PAGE_FAULT);
	fetch_pager_calls = 0;
	lm_mem_set_pager(&(lm_mem_pager_t){
	    fetch_pager_fault, fetch_pager_map_bits, NULL});
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.icount == 1 && vm.state.pc == 01000 &&
	    vm.state.sp == SP + 1);
	LM_CHECK(fetch_pager_calls == 1);
	LM_CHECK(lm_mem_peek(FEF_AT + 0400, &word) == LM_MEM_OK);
	/* The instruction's own fetch then hits: no further pager call. */
	half(01000, MOVE(D_PDL, 6, 0));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.icount == 2 && vm.state.pc == 01001 &&
	    vm.state.sp == SP + 2 && fetch_pager_calls == 1);
	lm_mem_set_pager(NULL);
}

/*
 * Without a pager the fetch the boundary follows stops there, after the
 * instruction before it is counted, naming the instruction it fetched.
 */
LM_TEST(interp_fetch_before_the_boundary_stops_at_it_without_a_pager)
{
	next_instruction_on_a_missing_page();
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.icount == 1 && vm.state.pc == 01000 &&
	    vm.state.sp == SP + 1);
	LM_CHECK(vm.state.stop.pc == 01000 && vm.state.stop.fef == vm.state.fef);
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_PAGE_FAULT &&
	    vm.state.stop.mem.access == LM_MEM_CODE_FETCH &&
	    vm.state.stop.mem.address == FEF_AT + 0400);
}

/*
 * Section 12: data movement, list and predicate operations. The memory
 * of 12.14: the CDR-coded list (1 2 3) at LIST_AT, a full node at
 * NODE_AT (FIX 7, then LIST LIST_AT; the contract's 200000 is the FEF
 * here), and LOCAL|0 at 5003 holding LIST LIST_AT.
 */
enum { OP_CAR = 3, OP_CDR, OP_CADR, OP_CDDR, OP_CDAR, OP_CAAR };

#define CXR(op, dest, reg, offset) main_op((op), (dest), (reg), (offset))

static uint16_t
nd2(unsigned sub, unsigned reg, unsigned offset)
{
	return (uint16_t)((sub << 13) | (10u << 9) | (reg << 6) | offset);
}

static uint16_t
nd4(unsigned sub, unsigned low)
{
	return (uint16_t)((sub << 13) | (14u << 9) | low);
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | (13u << 9) | number);
}

enum { ND2_EQ = 3, ND2_SETE_CDR, ND2_SETE_CDDR };
enum { ND3_SET_NIL = 3, ND3_SET_ZERO, ND3_PUSH_E };
enum { ND4_PUSH_NUMBER = 3, ND4_PUSH_CDR_STORE_CAR_IF_CONS = 6 };
enum {
	MISC_POPPDL_2 = 146, MISC_POPPDL_4 = 148, MISC_POPPDL_11 = 153,
	MISC_CADDR = 171, MISC_CADDDR = 183, MISC_NOT = 226, MISC_ATOM = 227,
	MISC_MEMQ = 264, MISC_P_DATA_TYPE = 292, MISC_P_CONTENTS_OFFSET = 343,
	MISC_EQ = 411, MISC_PAGE_STATUS = 431, MISC_CHANGE_PAGE_STATUS = 401,
	MISC_COMPUTE_PAGE_HASH = 363, MISC_PAGE_TRACE = 294,
};

static void
lists(void)
{
	setup();
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_FIX, 2));
	poke(LIST_AT + 2, w(LM_CDR_NIL, LM_DTP_FIX, 3));
	poke(NODE_AT, FIX(7));
	poke(NODE_AT + 1, LIST(LIST_AT));
	poke(AP + 3, LIST(LIST_AT));
}

/* Runs one more instruction at CODE_PC, as if it were the first. */
static lm_run_t
again(uint16_t first)
{
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	return run1(first, 0);
}

/* Pushes the word, CDR-NEXT, as an argument for a MISC instruction. */
static void
arg(lm_q_t q)
{
	vm.state.sp++;
	poke(vm.state.sp, lm_q_with_cdr_code(q, LM_CDR_NEXT));
}

LM_TEST(list_e18_car_pushes_the_first_element)
{
	lists();
	LM_CHECK(run1(CXR(OP_CAR, D_PDL, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(1) && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
}

LM_TEST(list_e19_cdr_next_does_not_read_the_next_word)
{
	lists();
	poke(LIST_AT + 1, w(0, LM_DTP_TRAP, 0));
	LM_CHECK(run1(CXR(OP_CDR, D_IGNORE, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 1));
}

LM_TEST(list_e20_cddr_then_cdr_nil)
{
	lists();
	LM_CHECK(run1(CXR(OP_CDDR, D_IGNORE, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 2));
	lists();
	poke(AP + 4, LIST(LIST_AT + 2));
	LM_CHECK(run1(CXR(OP_CDR, D_IGNORE, 5, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
}

LM_TEST(list_e21_cdr_normal_reads_the_next_word)
{
	lists();
	poke(AP + 4, LIST(NODE_AT));
	LM_CHECK(run1(CXR(OP_CDR, D_IGNORE, 5, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT));
}

LM_TEST(list_e22_forwarded_cell_is_followed_by_car_and_cdr)
{
	lists();
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_HEADER_FORWARD, 0300000));
	poke(0300000, FIX(2));
	poke(0300001, LIST(0400100));
	poke(AP + 4, LIST(LIST_AT + 1));
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(2));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(0400100));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 1));
}

LM_TEST(list_e23_one_q_forward_cdr_takes_the_forwards_cdr_code)
{
	lists();
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_ONE_Q_FORWARD, ONEQ_AT));
	poke(ONEQ_AT, FIX(9));
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(9));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 1));
}

/* Sets one error-mode field of %MODE-FLAGS, keeping the others. */
static void
set_mode(uint32_t pos, uint32_t mask, uint32_t mode)
{
	lm_q_t *flags = a_word(LM_MVAR_MODE_FLAGS);

	*flags = (*flags & ~mask) | (mode << pos);
}

LM_TEST(list_e24_car_of_nil_and_of_a_number_by_the_error_modes)
{
	lists();
	poke(AP + 4, NIL);
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
	/* Car-of-number mode 0: ARGTYP with t the number, pc past. */
	poke(AP + 4, FIX(5));
	LM_CHECK(again(CXR(OP_CAR, D_PDL, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP") && vm.state.t == FIX(5) && vm.state.sp == SP);
	/* Mode 1: NIL; modes 2 and 3 trap. */
	set_mode(LM_M_FLAGS_CAR_NUM_MODE_POS, LM_M_FLAGS_CAR_NUM_MODE_MASK, 1);
	LM_CHECK(again(CXR(OP_CAR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
	set_mode(LM_M_FLAGS_CAR_NUM_MODE_POS, LM_M_FLAGS_CAR_NUM_MODE_MASK, 2);
	LM_CHECK(again(CXR(OP_CAR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
	/* Characters and extended numbers are numbers. */
	set_mode(LM_M_FLAGS_CAR_NUM_MODE_POS, LM_M_FLAGS_CAR_NUM_MODE_MASK, 1);
	poke(AP + 4, w(0, LM_DTP_CHARACTER, 0101));
	LM_CHECK(again(CXR(OP_CAR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == NIL);
}

LM_TEST(list_car_of_a_symbol_by_the_car_of_symbol_mode)
{
	lists();
	poke(AP + 4, w(0, LM_DTP_SYMBOL, SYM_AT));
	/* Mode 1: a symbol other than NIL traps. */
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP") && vm.state.t == w(0, LM_DTP_SYMBOL, SYM_AT));
	set_mode(LM_M_FLAGS_CAR_SYM_MODE_POS, LM_M_FLAGS_CAR_SYM_MODE_MASK, 2);
	LM_CHECK(again(CXR(OP_CAR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
	set_mode(LM_M_FLAGS_CAR_SYM_MODE_POS, LM_M_FLAGS_CAR_SYM_MODE_MASK, 0);
	poke(AP + 4, NIL);
	LM_CHECK(again(CXR(OP_CAR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP") && vm.state.t == NIL);
}

LM_TEST(list_cdr_of_a_symbol_by_the_cdr_of_symbol_mode)
{
	lists();
	poke(AP + 4, w(0, LM_DTP_SYMBOL, SYM_AT));
	poke(SYM_AT + 3, w(LM_CDR_NEXT, LM_DTP_LIST, LIST_AT));
	poke(AP + 5, NIL);
	LM_CHECK(run1(CXR(OP_CDR, D_IGNORE, 5, 2), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
	/* Mode 2 is the symbol itself (U7). */
	set_mode(LM_M_FLAGS_CDR_SYM_MODE_POS, LM_M_FLAGS_CDR_SYM_MODE_MASK, 2);
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == w(0, LM_DTP_SYMBOL, SYM_AT));
	/* Mode 3: the property list, read through a locative; NIL for NIL. */
	set_mode(LM_M_FLAGS_CDR_SYM_MODE_POS, LM_M_FLAGS_CDR_SYM_MODE_MASK, 3);
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 2)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
	/* A transport trap in the property-list read leaves the locative. */
	poke(SYM_AT + 3, w(0, LM_DTP_NULL, SYMBOL_AT));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP"));
	LM_CHECK(vm.state.t == w(0, LM_DTP_LOCATIVE, SYM_AT + 3));
	set_mode(LM_M_FLAGS_CDR_SYM_MODE_POS, LM_M_FLAGS_CDR_SYM_MODE_MASK, 0);
	vm.state.sp = SP;
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 2)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
}

LM_TEST(list_cdr_of_a_number_by_the_cdr_of_number_mode)
{
	lists();
	poke(AP + 4, FIX(5));
	LM_CHECK(run1(CXR(OP_CDR, D_IGNORE, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP") && vm.state.t == FIX(5));
	set_mode(LM_M_FLAGS_CDR_NUM_MODE_POS, LM_M_FLAGS_CDR_NUM_MODE_MASK, 1);
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
}

LM_TEST(list_car_and_cdr_of_a_locative_read_its_cell)
{
	lists();
	poke(AP + 4, w(0, LM_DTP_LOCATIVE, LIST_AT + 1));
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(2));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(2));
}

LM_TEST(list_car_of_other_types_traps_and_of_an_instance_stops)
{
	lists();
	poke(AP + 4, w(0, LM_DTP_ARRAY_POINTER, MAP_AT));
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
	poke(AP + 4, w(0, 31, 0));
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
	poke(AP + 4, w(0, LM_DTP_INSTANCE, INST_AT));
	LM_CHECK(again(CXR(OP_CAR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(again(CXR(OP_CDR, D_IGNORE, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
}

LM_TEST(list_transport_trap_in_a_step_keeps_the_steps_input)
{
	lists();
	poke(LIST_AT + 1, w(LM_CDR_NIL, LM_DTP_NULL, LIST_AT));
	poke(AP + 4, LIST(LIST_AT + 1));
	LM_CHECK(run1(CXR(OP_CADR, D_PDL, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP") && vm.state.t == LIST(LIST_AT + 1));
	LM_CHECK(vm.state.sp == SP + 2 && peek(SP + 1) == FIX(LIST_AT) &&
	    peek(SP + 2) == FIX(LM_DTP_NULL));
	/* CDR-NORMAL's read traps the same way, t the cell's list. */
	lists();
	poke(NODE_AT + 1, w(0, LM_DTP_TRAP, NODE_AT));
	poke(AP + 4, LIST(NODE_AT));
	LM_CHECK(run1(CXR(OP_CDR, D_IGNORE, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP") && vm.state.t == LIST(NODE_AT));
}

LM_TEST(list_e25_cdr_error_traps_bad_cdr_code)
{
	lists();
	poke(INST_AT, w(LM_CDR_ERROR, LM_DTP_FIX, 0));
	poke(AP + 4, LIST(INST_AT));
	LM_CHECK(run1(CXR(OP_CDR, D_PDL, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("BAD-CDR-CODE") && vm.state.t == LIST(INST_AT));
	LM_CHECK(vm.state.stop.address == LIST(INST_AT) && vm.state.sp == SP);
	/* Forwarded, the argument is the location the forward led to. */
	poke(INST_AT, w(LM_CDR_NEXT, LM_DTP_HEADER_FORWARD, INST_AT + 4));
	poke(INST_AT + 4, w(LM_CDR_ERROR, LM_DTP_FIX, 0));
	LM_CHECK(again(CXR(OP_CDR, D_PDL, 5, 1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("BAD-CDR-CODE"));
	LM_CHECK(vm.state.stop.address == LIST(INST_AT + 4));
}

LM_TEST(list_caar_cadr_and_cdar_run_their_steps_in_order)
{
	lists();
	poke(NODE_AT + 2, w(LM_CDR_NIL, LM_DTP_LIST, LIST_AT));
	poke(AP + 4, LIST(NODE_AT + 2));
	LM_CHECK(run1(CXR(OP_CAAR, D_IGNORE, 5, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(1));
	LM_CHECK(again(CXR(OP_CDAR, D_IGNORE, 5, 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 1));
	LM_CHECK(again(CXR(OP_CADR, D_IGNORE, 5, 0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(2));
}

LM_TEST(list_operations_stop_before_starting_while_nil_is_unknown)
{
	lists();
	vm.true_known = false;
	LM_CHECK(run1(CXR(OP_CAR, D_PDL, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.t == FIX(1));
	LM_CHECK(vm.state.sp == SP && vm.state.stop.trap == NULL);
}

LM_TEST(list_mode_flags_read_failure_stops)
{
	lists();
	LM_CHECK(lm_mem_set_device(LM_DEVICE_M_MEMORY, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	poke(AP + 4, FIX(5));
	LM_CHECK(run1(CXR(OP_CAR, D_IGNORE, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.has_mem);
	LM_CHECK(vm.state.stop.mem.status == LM_MEM_NO_DEVICE);
}

LM_TEST(list_caddr_and_cadddr_pop_their_argument)
{
	lists();
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_CADDR, D_PDL), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(3) && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 3));
	/* The fourth element of (1 2 3) is NIL, by car-of-symbol mode 1. */
	lists();
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_CADDDR, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP);
	lists();
	arg(FIX(4));
	LM_CHECK(run1(misc(MISC_CADDR, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP") && vm.state.t == FIX(4) && vm.state.sp == SP);
}

LM_TEST(list_e26_sete_cdr_stores_the_cdr_back)
{
	lists();
	poke(AP + 3, w(LM_CDR_NEXT, LM_DTP_LIST, LIST_AT));
	LM_CHECK(run1(nd2(ND2_SETE_CDR, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 1));
	LM_CHECK(peek(AP + 3) == LIST(LIST_AT + 1) && vm.state.sp == SP);
	LM_CHECK(again(nd2(ND2_SETE_CDDR, 5, 0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && peek(AP + 3) == NIL);
}

LM_TEST(list_sete_cdr_to_a_fef_slot_keeps_its_cdr_code)
{
	lists();
	poke(FEF_AT + 012, w(LM_CDR_NIL, LM_DTP_LIST, LIST_AT));
	LM_CHECK(run1(nd2(ND2_SETE_CDR, 0, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 1));
	LM_CHECK(peek(FEF_AT + 012) == w(LM_CDR_NIL, LM_DTP_LIST, LIST_AT + 1));
	/* A PDL-POP operand pops, then the store to register 7 stops. */
	lists();
	arg(LIST(LIST_AT));
	LM_CHECK(run1(nd2(ND2_SETE_CDR, 7, 077), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP);
	LM_CHECK(vm.state.t == LIST(LIST_AT + 1) && vm.state.stop.trap == NULL);
}

LM_TEST(list_e27_eq_compares_the_operand_with_the_popped_word)
{
	lists();
	poke(SP, w(LM_CDR_NEXT, LM_DTP_LIST, LIST_AT));
	LM_CHECK(run1(nd2(ND2_EQ, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_SYM && vm.state.sp == SP - 1);
	lists();
	LM_CHECK(run1(nd2(ND2_EQ, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP - 1);
	/* EQ PDL-POP compares the top two words. */
	lists();
	arg(FIX(7));
	LM_CHECK(run1(nd2(ND2_EQ, 7, 077), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_SYM && vm.state.sp == SP - 1);
}

LM_TEST(list_misc_eq_not_and_atom_deliver_t_or_nil)
{
	lists();
	arg(FIX(3));
	arg(w(LM_CDR_NIL, LM_DTP_FIX, 3));
	LM_CHECK(run1(misc(MISC_EQ, D_PDL), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_SYM && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == lm_q_with_cdr_code(T_SYM, LM_CDR_NEXT));
	lists();
	arg(FIX(3));
	arg(FIX(4));
	LM_CHECK(run1(misc(MISC_EQ, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP);
	lists();
	arg(NIL);
	LM_CHECK(run1(misc(MISC_NOT, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_SYM && vm.state.sp == SP);
	arg(FIX(0));
	LM_CHECK(again(misc(MISC_NOT, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP);
	arg(LIST(LIST_AT));
	LM_CHECK(again(misc(MISC_ATOM, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP);
	arg(w(0, LM_DTP_STACK_CLOSURE, 0));
	LM_CHECK(again(misc(MISC_ATOM, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_SYM && vm.state.sp == SP);
	arg(w(0, LM_DTP_HEADER, 0));
	LM_CHECK(again(misc(MISC_ATOM, D_IGNORE)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT));
	arg(w(0, 30, 0));
	LM_CHECK(again(misc(MISC_ATOM, D_IGNORE)) == LM_STOP_HALT);
}

LM_TEST(list_set_nil_and_set_zero_store_without_a_fetch)
{
	lists();
	poke(AP + 3, w(0, LM_DTP_TRAP, 0));
	LM_CHECK(run1(nd3(ND3_SET_NIL, 5, 0), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && peek(AP + 3) == NIL);
	LM_CHECK(again(nd3(ND3_SET_ZERO, 5, 0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(0) && peek(AP + 3) == FIX(0));
	poke(FEF_AT + 012, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(again(nd3(ND3_SET_NIL, 0, 012)) == LM_STOP_BUDGET);
	LM_CHECK(peek(FEF_AT + 012) == lm_q_with_cdr_code(NIL, LM_CDR_NEXT));
	LM_CHECK(again(nd3(ND3_SET_ZERO, 4, 0)) == LM_STOP_UNIMPLEMENTED);
}

LM_TEST(list_e28_push_number_pushes_and_sets_t_with_cdr_next)
{
	lists();
	LM_CHECK(run1(nd4(ND4_PUSH_NUMBER, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 012));
	LM_CHECK(vm.state.t == w(LM_CDR_NEXT, LM_DTP_FIX, 012));
	LM_CHECK(again(nd4(ND4_PUSH_NUMBER, 0777)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == w(LM_CDR_NEXT, LM_DTP_FIX, 0777));
}

LM_TEST(list_e29_push_e_pushes_a_locative_and_marks_the_frame)
{
	lists();
	LM_CHECK(run1(nd3(ND3_PUSH_E, 5, 2), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP + 1 && vm.state.t == FIX(1));
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_LOCATIVE, AP + 5));
	LM_CHECK(peek(AP - 1) == FIX(3 | LM_LP_ENS_UNSAFE_REST_ARG_MASK));
	lists();
	LM_CHECK(run1(nd3(ND3_PUSH_E, 6, 1), 0) == LM_STOP_BUDGET);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_LOCATIVE, AP + 2));
	LM_CHECK(peek(AP - 1) == FIX(3 | LM_LP_ENS_UNSAFE_REST_ARG_MASK));
}

LM_TEST(list_push_e_of_a_fef_slot_follows_its_forwards_without_trapping)
{
	lists();
	poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, EVCP_AT));
	poke(EVCP_AT, w(0, LM_DTP_NULL, SYMBOL_AT));
	LM_CHECK(run1(nd3(ND3_PUSH_E, 0, 012), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(1));
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_LOCATIVE, EVCP_AT));
	LM_CHECK(peek(AP - 1) == FIX(3));
	/* An unforwarded slot is its own location. */
	poke(FEF_AT + 012, FIX(5));
	LM_CHECK(again(nd3(ND3_PUSH_E, 0, 012)) == LM_STOP_BUDGET);
	LM_CHECK(peek(SP + 2) == w(LM_CDR_NEXT, LM_DTP_LOCATIVE, FEF_AT + 012));
}

LM_TEST(list_push_e_of_registers_4_and_7_traps_without_pushing)
{
	lists();
	LM_CHECK(run1(nd3(ND3_PUSH_E, 4, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ILLEGAL-INSTRUCTION") && vm.state.sp == SP);
	LM_CHECK(again(nd3(ND3_PUSH_E, 7, 077)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ILLEGAL-INSTRUCTION") && vm.state.sp == SP);
	LM_CHECK(vm.state.t == FIX(1) && peek(AP - 1) == FIX(3));
}

LM_TEST(list_push_cdr_store_car_if_cons)
{
	lists();
	arg(LIST(LIST_AT));
	LM_CHECK(run1(nd4(ND4_PUSH_CDR_STORE_CAR_IF_CONS, (5u << 6) | 1u), 0) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_SYM && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == LIST(LIST_AT + 1) && peek(AP + 4) == FIX(1));
	/* Not a list: NIL, the pop only. */
	lists();
	arg(FIX(2));
	LM_CHECK(run1(nd4(ND4_PUSH_CDR_STORE_CAR_IF_CONS, (5u << 6) | 1u), 0) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP);
	/* A store that stops leaves the cdr pushed. */
	lists();
	arg(LIST(LIST_AT));
	LM_CHECK(run1(nd4(ND4_PUSH_CDR_STORE_CAR_IF_CONS, (4u << 6) | 1u), 0) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.sp == SP + 1 && peek(SP + 1) == LIST(LIST_AT + 1));
	LM_CHECK(vm.state.t == FIX(1));
}

LM_TEST(list_e30_memq_returns_the_link_whose_car_is_the_item)
{
	lists();
	arg(FIX(3));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 2));
	LM_CHECK(vm.state.sp == SP);
	lists();
	arg(FIX(4));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_PDL), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP + 1);
	lists();
	arg(FIX(4));
	arg(NIL);
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
}

LM_TEST(list_memq_through_a_forwarded_cell_runs_the_whole_cdr_step)
{
	lists();
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_HEADER_FORWARD, 0300000));
	poke(0300000, FIX(2));
	poke(0300001, LIST(LIST_AT + 2));
	arg(FIX(3));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LIST(LIST_AT + 2));
	/* A one-Q forward is followed for the car; its own CDR code is used. */
	lists();
	poke(LIST_AT, w(LM_CDR_NIL, LM_DTP_ONE_Q_FORWARD, ONEQ_AT));
	poke(ONEQ_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 9));
	arg(FIX(3));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL);
}

LM_TEST(list_memq_of_a_dotted_list_takes_the_atom_into_the_car_step)
{
	lists();
	poke(LIST_AT + 2, w(LM_CDR_NORMAL, LM_DTP_FIX, 3));
	poke(LIST_AT + 3, FIX(5));
	arg(FIX(4));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	/* The trap in the car part finds t saved on the stack. */
	LM_CHECK(trapped("ARGTYP") && vm.state.t == FIX(5));
	LM_CHECK(vm.state.sp == SP + 1 && peek(SP + 1) == FIX(5));
	/* Car-of-number and cdr-of-number mode 1: both NIL, the walk ends. */
	set_mode(LM_M_FLAGS_CAR_NUM_MODE_POS, LM_M_FLAGS_CAR_NUM_MODE_MASK, 1);
	set_mode(LM_M_FLAGS_CDR_NUM_MODE_POS, LM_M_FLAGS_CDR_NUM_MODE_MASK, 1);
	vm.state.sp = SP;
	arg(FIX(4));
	arg(LIST(LIST_AT));
	LM_CHECK(again(misc(MISC_MEMQ, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL && vm.state.sp == SP);
}

LM_TEST(list_memq_of_a_forward_halts)
{
	lists();
	arg(FIX(4));
	arg(w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, EVCP_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT));
}

LM_TEST(list_memq_of_a_circular_list_stops_as_at_its_start)
{
	lists();
	poke(NODE_AT, FIX(7));
	poke(NODE_AT + 1, LIST(NODE_AT));
	arg(FIX(4));
	arg(LIST(NODE_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.stop.address == LIST(NODE_AT));
	LM_CHECK(vm.state.sp == SP + 2 && vm.state.t == FIX(1));
	LM_CHECK(vm.state.pc == CODE_PC);
}

LM_TEST(list_e31_poppdl_flushes_the_open_call_block)
{
	lists();
	vm.state.sp = 05020;
	vm.state.ipmark = 05016;
	poke(05013, FIX(016u << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS));
	LM_CHECK(run1(misc(MISC_POPPDL_4, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == 05014 && vm.state.ipmark == AP);
	LM_CHECK(vm.state.t == FIX(1));
	/* POPPDL-2 and POPPDL-11 (9) above ipmark only pop. */
	lists();
	vm.state.sp = 05020;
	LM_CHECK(run1(misc(MISC_POPPDL_2, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == 05016 && vm.state.ipmark == AP);
	vm.state.sp = 05020;
	LM_CHECK(again(misc(MISC_POPPDL_11, D_PDL)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == 05010);
	LM_CHECK(peek(05010) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
}

LM_TEST(list_poppdl_below_the_frame_traps_and_bad_deltas_stop)
{
	lists();
	LM_CHECK(run1(misc(MISC_POPPDL_11, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ILLEGAL-INSTRUCTION") && vm.state.sp == SP - 9);
	/* A delta of 0, or one below ap, stops with a report. */
	lists();
	vm.state.sp = 05020;
	vm.state.ipmark = 05016;
	poke(05013, FIX(0));
	LM_CHECK(run1(misc(MISC_POPPDL_4, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.ipmark == 05016 && vm.state.sp == 05014);
	poke(05013, FIX(017u << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS));
	vm.state.sp = 05020;
	LM_CHECK(again(misc(MISC_POPPDL_4, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.ipmark == 05016);
	/* A pop below the regular PDL faults. */
	lists();
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP - 1;
	LM_CHECK(run1(misc(MISC_POPPDL_4, D_IGNORE), 0) == LM_STOP_FAULT);
	LM_CHECK(vm.state.sp == SP);
}

LM_TEST(list_e32_p_contents_offset_reads_from_the_header)
{
	lists();
	poke(MAP_AT, w(0, LM_DTP_ARRAY_HEADER, 0));
	poke(MAP_AT + 2, FIX(044));
	arg(w(0, LM_DTP_ARRAY_POINTER, MAP_AT));
	arg(FIX(2));
	LM_CHECK(run1(misc(MISC_P_CONTENTS_OFFSET, D_IGNORE), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(044) && vm.state.sp == SP);
	/* After a header forward, a negative offset wraps from the new home. */
	poke(MAP_AT + 010, w(0, LM_DTP_HEADER_FORWARD, MAP_AT + 020));
	poke(MAP_AT + 017, FIX(055));
	poke(MAP_AT + 020, w(0, LM_DTP_ARRAY_HEADER, 0));
	arg(w(0, LM_DTP_ARRAY_POINTER, MAP_AT + 010));
	arg(w(0, LM_DTP_FIX, LM_Q_POINTER_MASK));
	LM_CHECK(again(misc(MISC_P_CONTENTS_OFFSET, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(055));
	/* A transport trap in the first read keeps t. */
	poke(MAP_AT + 030, w(0, LM_DTP_NULL, MAP_AT));
	arg(w(0, LM_DTP_ARRAY_POINTER, MAP_AT + 030));
	arg(FIX(0));
	LM_CHECK(again(misc(MISC_P_CONTENTS_OFFSET, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP") && vm.state.t == FIX(055));
}

LM_TEST(list_e33_p_data_type_reads_raw)
{
	lists();
	poke(EVCP_AT, w(0, LM_DTP_NULL, EVCP_AT - 1));
	arg(w(0, LM_DTP_LOCATIVE, EVCP_AT));
	LM_CHECK(run1(misc(MISC_P_DATA_TYPE, D_PDL), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(LM_DTP_NULL));
	LM_CHECK(vm.state.sp == SP + 1);
	poke(EVCP_AT, w(LM_CDR_NIL, LM_DTP_HEADER_FORWARD, 0));
	arg(w(0, LM_DTP_FIX, EVCP_AT));
	LM_CHECK(again(misc(MISC_P_DATA_TYPE, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == FIX(LM_DTP_HEADER_FORWARD));
}

LM_TEST(list_memq_that_does_not_end_restores_its_arguments)
{
	/* (1 2 3 . L), L a locative to a cell holding L: CARCDR-NOT-LIST. */
	lists();
	poke(LIST_AT + 2, w(LM_CDR_NORMAL, LM_DTP_FIX, 3));
	poke(LIST_AT + 3, w(0, LM_DTP_LOCATIVE, NODE_AT + 4));
	poke(NODE_AT + 4, w(0, LM_DTP_LOCATIVE, NODE_AT + 4));
	arg(FIX(4));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.sp == SP + 2 && vm.state.t == FIX(1));
	LM_CHECK(vm.state.pc == CODE_PC);
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 4));
	LM_CHECK(peek(SP + 2) == w(LM_CDR_NEXT, LM_DTP_LIST, LIST_AT));
}

LM_TEST(list_memq_transport_trap_in_the_car_and_cdr_read_keeps_the_link)
{
	lists();
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_NULL, LIST_AT));
	arg(FIX(4));
	arg(LIST(LIST_AT));
	LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP") && vm.state.t == LIST(LIST_AT + 1));
	LM_CHECK(vm.state.sp == SP + 2 && peek(SP + 2) == FIX(LM_DTP_NULL));
}

LM_TEST(list_car_and_cdr_of_each_forward_type_halts)
{
	static const uint32_t types[] = {
		LM_DTP_GC_FORWARD, LM_DTP_ONE_Q_FORWARD, LM_DTP_HEADER_FORWARD,
		LM_DTP_BODY_FORWARD, LM_DTP_SELF_REF_POINTER, 29, 31,
	};

	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		lists();
		arg(FIX(4));
		arg(w(0, types[i], LIST_AT));
		LM_CHECK(run1(misc(MISC_MEMQ, D_IGNORE), 0) == LM_STOP_HALT);
		LM_CHECK(stopped(LM_STOP_HALT) && vm.state.sp == SP);
	}
}

LM_TEST(list_push_cdr_store_car_if_cons_to_register_7_stops_after_the_push)
{
	lists();
	arg(LIST(LIST_AT));
	LM_CHECK(run1(nd4(ND4_PUSH_CDR_STORE_CAR_IF_CONS, (7u << 6) | 070u), 0) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(same(vm.state.stop.row, "QIND4 PUSH-CDR-STORE-CAR-IF-CONS"));
	LM_CHECK(vm.state.sp == SP + 1 && peek(SP + 1) == LIST(LIST_AT + 1));
	LM_CHECK(vm.state.t == FIX(1));
}

LM_TEST(list_predicates_stop_before_starting_while_t_is_unknown)
{
	const uint16_t ops[] = {
		misc(MISC_NOT, D_IGNORE), misc(MISC_ATOM, D_IGNORE),
		misc(MISC_EQ, D_IGNORE), misc(MISC_MEMQ, D_IGNORE),
	};

	for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
		lists();
		vm.true_known = false;
		arg(NIL);
		arg(NIL);
		LM_CHECK(run1(ops[i], 0) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP + 2);
		LM_CHECK(vm.state.t == FIX(1) && vm.state.stop.trap == NULL);
	}
	lists();
	vm.nil_known = false;
	LM_CHECK(run1(nd3(ND3_SET_NIL, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(peek(AP + 3) == LIST(LIST_AT));
}

LM_TEST(list_misc_rows_hand_d_return_and_d_last_to_the_call_package)
{
	lists();
	arg(LIST(LIST_AT));
	/* The operation runs first; the frame's call state 0 stops the return. */
	LM_CHECK(run1(misc(MISC_CADDR, D_RETURN), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.t == FIX(3) && vm.state.sp == AP - 4);
	LM_CHECK(vm.state.stop.what != NULL && strstr(vm.state.stop.what, "S3.7") != NULL);
	lists();
	arg(NIL);
	vm.state.ipmark = SP;
	/* The pushed T is the last argument of the block at SP, a
	 * select-method, whose activation stops before the leave. */
	poke(SP, w(0, LM_DTP_SELECT_METHOD, 0));
	LM_CHECK(run1(misc(MISC_NOT, D_LAST), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.t == T_SYM && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP + 1) == lm_q_with_cdr_code(T_SYM, LM_CDR_NIL));
	LM_CHECK(vm.state.stop.address == LM_DTP_SELECT_METHOD);
}

/*
 * A frame a partial image does not hold stops the instruction with FAULT
 * naming the frame (docs/state-contract.md 6.2): here the second halfword
 * of a branch, on a page in such a frame.
 */
LM_TEST(interp_absent_frame_is_a_fault_naming_it)
{
	static const lm_q_t zero[LM_PAGE_SIZE];
	uint32_t absent = SETUP_PAGES + 1;

	LM_CHECK(lm_mem_init_partial(FRAMES) == LM_MEM_OK);
	for (uint32_t f = 0; f < absent; f++)
		LM_CHECK(lm_mem_load_frame(f, zero) == LM_MEM_OK);
	LM_CHECK(lm_mem_load_frame(absent + 1, zero) == LM_MEM_OK);
	LM_CHECK(lm_mem_load_frame(FRAMES - 1, zero) == LM_MEM_OK); /* table */
	setup_store();
	LM_CHECK(test_pht_map(NEXT_PAGE, absent, LM_XLATE_READ_WRITE, 0));
	/* Three pages long; the last, which lm_fef_open reads, present. */
	LM_CHECK(test_pht_map(NEXT_PAGE + 1, absent + 1, LM_XLATE_READ_WRITE, 0));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(3 * BIG_WORDS / 2));
	poke(FEF_AT + 3 * BIG_WORDS / 2 - 1, 0xffffffffu);
	half(0777, br(BR, 0777));
	vm.state.pc = 0777;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	LM_CHECK(stopped_at(0777, LM_STOP_FAULT, FIX(1)));
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_ABSENT &&
	    vm.state.stop.mem.access == LM_MEM_CODE_FETCH &&
	    vm.state.stop.mem.address == FEF_AT + 0400 &&
	    vm.state.stop.mem.detail == absent);
}

/*
 * The running FEF's code bounds hold for the instruction they are read
 * for: a store that shortens the FEF (MOVEM FEF|1, its length word) ends
 * its code at the next instruction, in the same run or in a new one.
 */
LM_TEST(interp_fef_shortened_by_a_store_ends_in_one_run_or_two)
{
	lm_run_t one;
	uint64_t one_icount;

	setup();
	vm.state.t = FIX(030);
	code(MOVEM(0, LM_FEFHI_STORAGE_LENGTH), MOVE(D_IGNORE, 5, 0));
	one = lm_run(&vm, 2);
	one_icount = vm.state.icount;

	setup();
	vm.state.t = FIX(030);
	code(MOVEM(0, LM_FEFHI_STORAGE_LENGTH), MOVE(D_IGNORE, 5, 0));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(lm_run(&vm, 1) == one && vm.state.icount == one_icount);
	LM_CHECK(one == LM_STOP_FAULT && one_icount == 1);
}

/*
 * State contract 1.1 (M-INST-BUFFER): an instruction in a word's first
 * halfword that stores into that word stops before the store, since the
 * CADR would run the second halfword it already fetched. The second
 * halfword makes the word a fixnum, so the store's typed write reaches
 * it. Past the run the host writes the word freely: the guard is off.
 */
LM_TEST(interp_store_into_its_own_word_from_the_first_halfword_stops)
{
	const uint16_t second = (uint16_t)(LM_DTP_FIX << (LM_Q_DATA_TYPE_POS - 16));
	const lm_q_t word = ((lm_q_t)second << 16) | MOVEM(0, CODE_PC / 2);

	setup();
	vm.state.t = FIX(5);
	LM_CHECK(lm_q_data_type(word) == LM_DTP_FIX);
	LM_CHECK(run1(MOVEM(0, CODE_PC / 2), second) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_RUNNING_WORD &&
	    vm.state.stop.mem.access == LM_MEM_TYPED_WRITE);
	LM_CHECK(peek(FEF_AT + CODE_PC / 2) == word);
	poke(FEF_AT + CODE_PC / 2, FIX(6));
}

/*
 * A pending sequence break is taken at the next boundary (state contract
 * D8); with no delivery yet (plan S3.8) the run stops there, before
 * running anything.
 */
LM_TEST(interp_pending_sequence_break_stops_at_the_boundary)
{
	setup();
	vm.state.sb_request = true;
	LM_CHECK(run1(MOVE(D_IGNORE, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.icount == 0 && vm.state.pc == CODE_PC &&
	    vm.state.stop.what != NULL &&
	    strstr(vm.state.stop.what, "sequence break") != NULL);
}

/*
 * The page-table misc rows pop their arguments and deliver their value
 * (docs/pager-contract.md 12); their table effects are tests/unit/
 * test_pager.c's.
 */
LM_TEST(page_misc_rows_pop_and_deliver)
{
	const lm_pht_t t = { .mask = TEST_PHT_MASK, .limit = TEST_PHT_WORDS };
	lm_q_t list_status = (lm_q_t)(LIST_AT | 0100u | 040u | 1u);

	setup();
	lm_pager_attach(&vm, NULL);
	arg(FIX(LIST_AT + 3));
	LM_CHECK(run1(misc(MISC_PAGE_STATUS, D_PDL), 0) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(list_status));
	LM_CHECK(vm.state.sp == SP + 1);
	arg(FIX(0360000u));	/* a page the table lacks */
	LM_CHECK(again(misc(MISC_PAGE_STATUS, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == NIL);
	arg(FIX(LIST_AT));
	arg(NIL);
	arg(NIL);
	LM_CHECK(again(misc(MISC_CHANGE_PAGE_STATUS, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == T_SYM);
	arg(FIX(LIST_AT + 3));
	LM_CHECK(again(misc(MISC_COMPUTE_PAGE_HASH, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == FIX(lm_pht_hash(&t, LIST_AT >> LM_PAGE_BITS)));
	arg(NIL);
	LM_CHECK(again(misc(MISC_PAGE_TRACE, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == NIL);
	arg(FIX(1));
	LM_CHECK(again(misc(MISC_PAGE_TRACE, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
}
