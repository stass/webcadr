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
#define NIL    w(0, LM_DTP_SYMBOL, SYMBOL_AT)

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
		.localp_known = true, .nil_known = true, .nil = NIL,
		.band = "LOD9",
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
	LM_CHECK(n == 11);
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
	LM_CHECK(lm_xlate_set(NEXT_PAGE, lm_xlate_entry(9, LM_XLATE_READ_WRITE, 0),
	    LM_XLATE_UNHASHED) == LM_MEM_OK);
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
	LM_CHECK(lm_xlate_set(NEXT_PAGE + 1, lm_xlate_entry(10,
	    LM_XLATE_READ_WRITE, 0), LM_XLATE_UNHASHED) == LM_MEM_OK);
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(3 * BIG_WORDS / 2));
	poke(FEF_AT + 3 * BIG_WORDS / 2 - 1, 0xffffffffu);
	half(0777, br(BR, 0777));
	vm.state.pc = 0777;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at(0777, LM_STOP_UNIMPLEMENTED, FIX(1)));
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_PAGE_FAULT);
	/* The pager brings the page in; the branch runs again from its PC. */
	LM_CHECK(lm_xlate_set(NEXT_PAGE, lm_xlate_entry(9, LM_XLATE_READ_WRITE,
	    0), LM_XLATE_UNHASHED) == LM_MEM_OK);
	half(01000, (uint16_t)(0100 - 0777 - 2));
	vm.state.pc = 0777;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(went(0100));
}
