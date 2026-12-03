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

#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm_test.h"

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

#define FIX(n) w(0, LM_DTP_FIX, (n))

/* The A-memory window's two words the interpreter reads. */
static lm_q_t self_word, mapping_table_word;

static lm_t vm;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

static bool
a_memory(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	(void)ctx;
	if (op != LM_DEVICE_READ)
		return false;
	if (vaddr == LM_AVAR_SELF)
		*word = self_word;
	else if (vaddr == LM_AVAR_SELF_MAPPING_TABLE)
		*word = mapping_table_word;
	else
		return false;
	return true;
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

static void
setup(void)
{
	static const uint32_t pages[] = {
		2, 9, 10, FEF_AT >> 8, EVCP_AT >> 8, SYMBOL_AT >> 8, INST_AT >> 8,
		MAP_AT >> 8,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(0, 0, LM_PAGED_LIMIT >> LM_PAGE_BITS) ==
	    LM_MEM_OK);
	for (uint32_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		LM_CHECK(lm_xlate_set(pages[i], lm_xlate_entry(i + 1,
		    LM_XLATE_READ_WRITE, 0), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, a_memory, NULL) ==
	    LM_MEM_OK);
	self_word = w(0, LM_DTP_INSTANCE, INST_AT);
	mapping_table_word = w(0, LM_DTP_ARRAY_POINTER, MAP_AT);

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
		.constants_known = true, .constants_origin = CONSTS,
		.localp_known = true, .band = "LOD9",
	};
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

LM_TEST(interp_local_before_the_first_return_stops)
{
	setup();
	vm.localp_known = false;
	LM_CHECK(run1(MOVE(D_IGNORE, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.t == FIX(1));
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

LM_TEST(interp_transport_trap_without_room_for_its_words_stops_before_pushing)
{
	setup();
	vm.pdl_limit = SP + 1;
	poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, EVCP_AT));
	poke(EVCP_AT, w(0, LM_DTP_NULL, 0300077));
	LM_CHECK(run1(MOVE(D_IGNORE, 0, 012), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.sp == SP && vm.state.t == FIX(1));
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

LM_TEST(interp_push_past_the_pdl_limit_stops)
{
	setup();
	vm.pdl_limit = SP;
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
	self_word = w(0, LM_DTP_SYMBOL, SYMBOL_AT);
	LM_CHECK(run1(MOVE(D_IGNORE, 7, 4), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("SELF-NOT-INSTANCE"));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, 0) && vm.state.sp == SP);
}

LM_TEST(interp_self_with_a_cdr_code_is_not_an_instance)
{
	setup();
	self_word = w(LM_CDR_NEXT, LM_DTP_INSTANCE, INST_AT);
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
	self_word = FIX(5);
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

LM_TEST(interp_e13_d_return_stops_after_the_fetch)
{
	setup();
	poke(AP + 3, FIX(5));
	LM_CHECK(run1(MOVE(D_RETURN, 5, 0), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.t == FIX(5) && vm.state.sp == SP);
}

LM_TEST(interp_e14_d_last_stops_after_the_fetch)
{
	setup();
	vm.state.ipmark = 05006;
	poke(AP + 2, FIX(4));
	LM_CHECK(run1(MOVE(D_LAST, 6, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.t == FIX(4));
	LM_CHECK(vm.state.sp == SP);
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
	/* CAR D-IGNORE LOCAL|1. */
	LM_CHECK(run1(main_op(3, D_IGNORE, 5, 1), 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.pc == CODE_PC);
	LM_CHECK(vm.state.stop.row == NULL && vm.state.stop.trap == NULL);
	LM_CHECK(vm.state.stop.op.len == 1 && same(vm.state.stop.op.name, "CAR"));
	LM_CHECK(vm.state.t == FIX(1) && vm.state.sp == SP);
}

LM_TEST(interp_invalid_encoding_stops)
{
	setup();
	/* A branch kind the microcode's dispatch traps on (test_fef.c). */
	LM_CHECK(run1((uint16_t)((7u << 13) | (12u << 9) | 3u), 0) ==
	    LM_STOP_UNIMPLEMENTED);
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
			LM_CHECK(h->sub < 0 ? same(row->kind, "OPCODE") :
			    same(row->kind, "SUBOP") && row->value == (unsigned)h->sub);
		}
		LM_CHECK(found);
	}
	LM_CHECK(n == 3);
}
