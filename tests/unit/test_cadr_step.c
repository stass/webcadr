/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The step (lm_step, docs/machine-contract.md sections 2 to 7). Each test
 * names the contract rule it checks. Words are built from the generated
 * field positions and run from the control store, with a stub standing
 * in for the bus interface that sections 8 to 12 own.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm_test.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define F(field, value) ((uint64_t)(value) << LM_CADR_F_##field##_POS)
#define ONES UINT32_C(0xffffffff)

/* Word builders. */

static uint64_t
msrc(uint32_t code)
{
	return F(M_FUNCTIONAL, 1) | F(M_ADDRESS, code);
}

static uint64_t
dest_f(uint32_t code)
{
	return F(DEST_FUNCTIONAL, code);
}

static uint64_t
dest_a(uint32_t address)
{
	return F(DEST_A_SELECT, 1) | F(DEST_A_ADDRESS, address);
}

/* An ALU word with the normal output bus. */
static uint64_t
alu(uint32_t function, uint64_t fields)
{
	return F(OPCODE, LM_CADR_CLASS_ALU) | F(OUTPUT_BUS, LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL) |
	       F(ALU_FUNCTION, function) | fields;
}

/* A JUMP that always transfers. */
static uint64_t
jump(uint32_t transfer, uint32_t n, uint32_t target)
{
	return F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_TRANSFER, transfer) | F(JUMP_N, n) |
	       F(JUMP_NEW_PC, target) | F(JUMP_TEST_KIND, 1) | F(JUMP_TEST, LM_CADR_JCOND_JUMP_ALWAYS);
}

static uint64_t
jump_if(uint32_t test, uint64_t fields)
{
	return F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_TRANSFER, LM_CADR_XFER_BRANCH) |
	       F(JUMP_NEW_PC, 900) | F(JUMP_TEST_KIND, 1) | F(JUMP_TEST, test) | fields;
}

static uint64_t
dispatch(uint32_t address, uint64_t fields)
{
	return F(OPCODE, LM_CADR_CLASS_DISPATCH) | F(DISPATCH_ADDRESS, address) | fields;
}

static uint32_t
dmem(uint32_t transfer, uint32_t n, uint32_t target)
{
	return target | (n << LM_CADR_DMEM_N_POS) | ((transfer & 1u) << LM_CADR_DMEM_P_POS) |
	       ((transfer >> 1) << LM_CADR_DMEM_R_POS);
}

/* The bus stub: records each request and answers from a table. */

typedef struct stub {
	lm_cadr_request_t made[8];
	uint32_t vma[8];  /* VMA as each request found it */
	size_t count;
	uint32_t answer[LM_CADR_REQUEST_INTERRUPT + 1];
	lm_cadr_bus_result_t result[LM_CADR_REQUEST_INTERRUPT + 1];
	bool write_mode; /* a WRITE stores MD in the mode register */
} stub_t;

static stub_t stub;

/* A refused request names the access 0100 + its index among the calls. */
static lm_cadr_bus_result_t
stub_call(void *context, lm_cadr_t *m, lm_cadr_request_t request, uint32_t *value,
          lm_cadr_access_t *access)
{
	stub_t *s = context;

	LM_CHECK(*value == 0 && access->address == 0);
	if (s->count < COUNT(s->made)) {
		s->made[s->count] = request;
		s->vma[s->count] = m->vma;
	}
	s->count++;
	if (s->result[request] != LM_CADR_BUS_OK) {
		*access = (lm_cadr_access_t){.address = 0100u + (uint32_t)s->count - 1u,
		                             .write = request == LM_CADR_REQUEST_WRITE};
		return s->result[request];
	}
	if (s->write_mode && request == LM_CADR_REQUEST_WRITE)
		lm_cadr_fetch_write_mode(m->fetch, m->md);
	*value = s->answer[request];
	return LM_CADR_BUS_OK;
}

static void
set_dmem(lm_cadr_t *m, uint32_t address, uint32_t value)
{
	*lm_cadr_dmem(m, address) = value;
}

static const lm_cadr_bus_t bus = {.call = stub_call, .context = &stub};
static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static lm_cadr_measure_t measure;
static lm_cadr_stop_t stop;

/* A powered-on machine running the control store from pc. */
static lm_cadr_t *
machine_at(uint32_t pc)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_fetch_load_mode(fetch_source, UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS, false);
	lm_cadr_init(&machine, fetch_source);
	machine.upc = pc;
	machine.pending.unpc = pc + 1u;
	stub = (stub_t){0};
	measure = (lm_cadr_measure_t){0};
	return &machine;
}

static void
put(lm_cadr_t *m, uint32_t pc, uint64_t word)
{
	lm_cadr_fetch_store(m->fetch, pc, word);
}

static lm_cadr_status_t
step(lm_cadr_t *m)
{
	return lm_step(m, &measure, &bus, &stop);
}

static void
step_ok(lm_cadr_t *m)
{
	LM_CHECK(step(m) == LM_CADR_OK);
	LM_CHECK(stop.status == LM_CADR_OK);
}

/*
 * Runs count steps; pcs gets the address each executed (OPC slot 0) and
 * inhibited whether it was an inhibited step.
 */
static void
trace(lm_cadr_t *m, size_t count, uint32_t *pcs, bool *inhibited)
{
	for (size_t i = 0; i < count; i++) {
		inhibited[i] = m->pending.inhibit;
		step_ok(m);
		pcs[i] = m->opc[0];
	}
}

static void
check_trace(lm_cadr_t *m, const uint32_t *pcs, const bool *inhibited, size_t count)
{
	uint32_t got[8];
	bool got_inhibited[8];

	LM_CHECK(count <= COUNT(got));
	trace(m, count, got, got_inhibited);
	for (size_t i = 0; i < count; i++)
		LM_CHECK(got[i] == pcs[i] && got_inhibited[i] == inhibited[i]);
}

/* 2.1: the step */

LM_TEST(cadr_step_advances_upc_unpc_opc_and_the_step_count)
{
	lm_cadr_t *m = machine_at(16383);

	step_ok(m);
	LM_CHECK(m->opc[0] == 16383 && m->upc == 0 && m->pending.unpc == 1);
	LM_CHECK(m->counts.steps == 1);
	for (size_t i = 1; i < LM_CADR_OPC_REGISTERS; i++)
		LM_CHECK(m->opc[i] == 0);
}

LM_TEST(cadr_step_inhibited_step_has_no_effect_but_counts_and_sets_opc)
{
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETO, dest_a(5)));
	m->pending.inhibit = true;
	step_ok(m);
	LM_CHECK(m->a_memory[5] == 0 && !m->pending.inhibit);
	LM_CHECK(m->opc[0] == 10 && m->upc == 11 && m->counts.steps == 1);
}

/* 2.1 step 2, 2.3: every stop form leaves the whole state unchanged */

static void
check_stops_unchanged(lm_cadr_t *m, uint64_t word, lm_cadr_cause_t cause)
{
	static lm_cadr_t before;
	lm_cadr_measure_t measure_before;
	uint64_t generation;

	put(m, m->upc, word);
	generation = lm_cadr_fetch_generation(m->fetch);
	memcpy(&before, m, sizeof(before));
	measure_before = measure;
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(stop.status == LM_CADR_UNIMPLEMENTED && stop.cause == cause);
	LM_CHECK(stop.upc == before.upc);
	LM_CHECK(stop.word == (word | before.pending.oa));
	/* The stop record, which is not machine state, holds the terminal stop. */
	LM_CHECK(memcmp(&m->stopped, &stop, sizeof stop) == 0);
	before.stopped = stop;
	LM_CHECK(memcmp(&before, m, sizeof(before)) == 0);
	LM_CHECK(memcmp(&measure_before, &measure, sizeof(measure)) == 0);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == generation);
}

/* A machine whose pointers, pending group and marks are all in use. */
static lm_cadr_t *
busy_machine(void)
{
	lm_cadr_t *m = machine_at(40);

	m->pdl_pointer = 20;
	m->pdl[20] = 7;
	m->spc_pointer = 3;
	m->spc[3] = 100;
	m->pending.cs_write_due = true;
	m->pending.cs_write_address = 41;
	m->pending.cs_write_word = 99;
	m->pending.md_due = 2;
	m->pending.md_word = 5;
	measure.marks.pdl_marked = true;
	measure.marks.pdl_mark = 20;
	return m;
}

LM_TEST(cadr_step_each_stop_form_leaves_the_state_unchanged)
{
	const struct {
		uint64_t word;
		lm_cadr_cause_t cause;
	} cases[] = {
	    {F(STATISTICS, 1), LM_CADR_CAUSE_S1_STATISTICS},
	    {alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_ILLEGAL_4)), LM_CADR_CAUSE_S2_M_SOURCE},
	    {alu(LM_CADR_ALU_SETM, msrc(14)), LM_CADR_CAUSE_S2_M_SOURCE},
	    {jump(LM_CADR_XFER_BRANCH, 0, 5) | msrc(19), LM_CADR_CAUSE_S2_M_SOURCE},
	    {dispatch(0, msrc(23)), LM_CADR_CAUSE_S2_M_SOURCE},
	    {alu(LM_CADR_ALU_SETM, msrc(31)), LM_CADR_CAUSE_S2_M_SOURCE},
	    {alu(LM_CADR_ALU_SETM, F(DEST_UNUSED_24, 1) | F(DEST_M_ADDRESS, 6)),
	     LM_CADR_CAUSE_S3_DEST_UNUSED_24},
	    {alu(LM_CADR_ALU_SETO, F(DEST_UNUSED_24, 1) | dest_f(LM_CADR_DEST_PDL_BUFFER_POINTER)),
	     LM_CADR_CAUSE_S3_DEST_UNUSED_24},
	    {F(OPCODE, LM_CADR_CLASS_BYTE) | F(DEST_UNUSED_24, 1), LM_CADR_CAUSE_S3_DEST_UNUSED_24},
	    {alu(LM_CADR_ALU_SETM, dest_f(3)), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {alu(LM_CADR_ALU_SETM, dest_f(7)), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {alu(LM_CADR_ALU_SETM, dest_f(20)), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {alu(LM_CADR_ALU_SETM, dest_f(23)), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {F(OPCODE, LM_CADR_CLASS_BYTE) | dest_f(28), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {alu(LM_CADR_ALU_SETM, dest_f(31)), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL},
	    {alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP) |
	                               dest_f(LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH)),
	     LM_CADR_CAUSE_S5_POP_AND_PUSH},
	    {jump_if(LM_CADR_JCOND_ILLEGAL_0, 0), LM_CADR_CAUSE_S6_JUMP_TEST},
	    {jump_if(8, 0), LM_CADR_CAUSE_S6_JUMP_TEST},
	    {jump_if(31, 0), LM_CADR_CAUSE_S6_JUMP_TEST},
	    {dispatch(0, F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM) | F(POPJ, 1)),
	     LM_CADR_CAUSE_S7_POPJ},
	    {jump(LM_CADR_XFER_WRITE_I_MEM, 0, 5) | F(POPJ, 1), LM_CADR_CAUSE_S7_POPJ},
	    {dispatch(0, msrc(LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP) | F(POPJ, 1)),
	     LM_CADR_CAUSE_S7_POPJ},
	    {alu(LM_CADR_ALU_SETM, dest_f(LM_CADR_DEST_MICRO_STACK_DATA_PUSH) | F(POPJ, 1)),
	     LM_CADR_CAUSE_S7_POPJ},
	};

	for (size_t i = 0; i < COUNT(cases); i++)
		check_stops_unchanged(busy_machine(), cases[i].word, cases[i].cause);
}

LM_TEST(cadr_step_stop_forms_are_tested_in_order_s1_to_s7)
{
	check_stops_unchanged(busy_machine(), F(STATISTICS, 1) | alu(0, msrc(4)),
	                      LM_CADR_CAUSE_S1_STATISTICS);
	check_stops_unchanged(busy_machine(), alu(0, msrc(4) | dest_f(3)), LM_CADR_CAUSE_S2_M_SOURCE);
	check_stops_unchanged(busy_machine(),
	                      alu(0, msrc(LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP) | dest_f(5) |
	                                 F(POPJ, 1)),
	                      LM_CADR_CAUSE_S4_DEST_FUNCTIONAL);
}

LM_TEST(cadr_step_a_stop_form_built_by_oa_stops_and_keeps_oa)
{
	lm_cadr_t *m = busy_machine();

	m->pending.oa = F(STATISTICS, 1);
	check_stops_unchanged(m, alu(LM_CADR_ALU_SETO, dest_a(5)), LM_CADR_CAUSE_S1_STATISTICS);
	LM_CHECK(m->pending.oa == F(STATISTICS, 1));

	/* An OA high half that selects source 4. */
	m = busy_machine();
	m->pending.oa = msrc(4);
	check_stops_unchanged(m, alu(LM_CADR_ALU_SETM, 0), LM_CADR_CAUSE_S2_M_SOURCE);

	/* An OA low half that sets destination bit 24 of an M destination. */
	m = busy_machine();
	m->pending.oa = F(DEST_UNUSED_24, 1);
	check_stops_unchanged(m, alu(LM_CADR_ALU_SETO, F(DEST_M_ADDRESS, 6)),
	                      LM_CADR_CAUSE_S3_DEST_UNUSED_24);
	LM_CHECK(m->pending.oa == F(DEST_UNUSED_24, 1));
}

LM_TEST(cadr_step_inhibited_word_is_not_checked_for_stop_forms)
{
	lm_cadr_t *m = machine_at(10);

	put(m, 10, F(STATISTICS, 1));
	m->pending.inhibit = true;
	step_ok(m);
	LM_CHECK(m->counts.steps == 1);
}

LM_TEST(cadr_step_writing_jump_is_not_checked_for_its_condition_field_usim_default)
{
	lm_cadr_t *m = machine_at(10);

	put(m, 10, jump(LM_CADR_XFER_WRITE_I_MEM, 1, 20) & ~F(JUMP_TEST, 31));
	step_ok(m);
	LM_CHECK(m->pending.cs_write_due && !m->pending.inhibit && m->pending.unpc == 12);
}

/* 2.1 steps 6, 7 and 7.8: OA */

LM_TEST(cadr_step_oa_survives_an_inhibited_step_and_modifies_the_next_word_usim_default)
{
	lm_cadr_t *m = machine_at(19);

	put(m, 20, alu(LM_CADR_ALU_SETO, dest_a(5)));
	m->pending.oa = F(DEST_A_ADDRESS, 2);
	m->pending.inhibit = true;
	step_ok(m);
	LM_CHECK(m->pending.oa == F(DEST_A_ADDRESS, 2));
	step_ok(m);
	LM_CHECK(m->a_memory[7] == ONES && m->a_memory[5] == 0 && m->pending.oa == 0);
}

LM_TEST(cadr_step_oa_is_cleared_before_the_word_that_takes_it_executes)
{
	lm_cadr_t *m = machine_at(30);

	/* Word 30, given A source 3 through OA's high half, loads OA's low half. */
	put(m, 30, alu(LM_CADR_ALU_SETA, dest_f(LM_CADR_DEST_OA_REG_LOW)));
	put(m, 31, alu(LM_CADR_ALU_SETO, dest_a(8)));
	m->a_memory[3] = UINT32_C(1) << 14;
	m->pending.oa = F(A_SOURCE, 3);
	step_ok(m);
	LM_CHECK(m->pending.oa == (UINT64_C(1) << 14));
	step_ok(m);
	LM_CHECK(m->a_memory[9] == ONES && m->a_memory[8] == 0 && m->pending.oa == 0);
}

/* 2.1 step 12: the halt */

LM_TEST(cadr_step_halt_completes_the_jump_transfer_first)
{
	lm_cadr_t *m = machine_at(100);

	put(m, 100, jump(LM_CADR_XFER_CALL, 0, 500) | F(MISC, LM_CADR_MISC_HALT_CONS));
	LM_CHECK(step(m) == LM_CADR_HALT);
	LM_CHECK(stop.status == LM_CADR_HALT && stop.cause == LM_CADR_CAUSE_HALT);
	LM_CHECK(stop.upc == 100 && m->halted && m->counts.steps == 1);
	LM_CHECK(m->pending.unpc == 500 && m->spc_pointer == 1 && m->spc[1] == 102);
}

LM_TEST(cadr_step_halt_needs_no_transfer_and_only_a_jump_halts)
{
	lm_cadr_t *m = machine_at(100);

	put(m, 100, jump_if(LM_CADR_JCOND_JUMP_EQUAL, F(JUMP_INVERT, 1) |
	                                                  F(MISC, LM_CADR_MISC_HALT_CONS)));
	LM_CHECK(step(m) == LM_CADR_HALT && m->pending.unpc == 102);

	m = machine_at(100);
	put(m, 100, alu(LM_CADR_ALU_SETO, F(MISC, LM_CADR_MISC_HALT_CONS)));
	step_ok(m);
	put(m, 101, dispatch(0, F(MISC, LM_CADR_MISC_HALT_CONS)));
	step_ok(m);
	LM_CHECK(!m->halted);
}

LM_TEST(cadr_step_writing_jump_halts_with_its_write_pending)
{
	lm_cadr_t *m = machine_at(100);

	put(m, 100, jump(LM_CADR_XFER_WRITE_I_MEM, 0, 7) | F(MISC, LM_CADR_MISC_HALT_CONS));
	LM_CHECK(step(m) == LM_CADR_HALT && m->pending.cs_write_due);
}

/* 2.1 step 5: a read's word (docs/state-contract.md 1.3) */

LM_TEST(cadr_step_a_read_word_reaches_md_at_the_second_step_start)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.md_due = 2;
	m->pending.md_word = 0x55;
	step_ok(m);
	LM_CHECK(m->pending.md_due == 1 && m->md == 0);
	m->pending.inhibit = true;
	step_ok(m);
	LM_CHECK(m->md == 0x55 && m->pending.md_due == 0 && m->pending.md_word == 0);
}

/* 2.4: the write marks and the H18 count */

LM_TEST(cadr_step_h18_counts_a_read_of_the_word_the_previous_step_wrote)
{
	uint64_t push = alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH));
	uint64_t read = alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_C_PDL_BUFFER_POINTER));
	lm_cadr_t *m = machine_at(10);

	put(m, 10, push);
	put(m, 11, read);
	step_ok(m);
	LM_CHECK(measure.marks.pdl_marked && measure.marks.pdl_mark == 1);
	step_ok(m);
	LM_CHECK(measure.h18 == 1 && !measure.marks.pdl_marked);

	/* One step between: the mark is gone. */
	m = machine_at(10);
	put(m, 10, push);
	put(m, 11, 0);
	put(m, 12, read);
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 0);

	/* An inhibited step between clears the mark too. */
	m = machine_at(10);
	put(m, 10, push);
	put(m, 12, read);
	step_ok(m);
	m->pending.inhibit = true;
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 0);
}

LM_TEST(cadr_step_h18_counts_spc_reads_after_a_push_but_not_a_return)
{
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_MICRO_STACK_DATA_PUSH)));
	put(m, 11, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP)));
	step_ok(m);
	LM_CHECK(measure.marks.spc_marked && measure.marks.spc_mark == 1);
	step_ok(m);
	LM_CHECK(measure.h18 == 1 && m->spc_pointer == 0);

	m = machine_at(10);
	put(m, 10, jump(LM_CADR_XFER_CALL, 0, 20));
	put(m, 20, jump(LM_CADR_XFER_RETURN, 0, 0));
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 0);
}

/* 2.2, 4.1, 4.2: sources and destinations through the step */

LM_TEST(cadr_step_sources_are_read_before_the_destination_uses_the_pointer)
{
	lm_cadr_t *m = machine_at(10);

	m->pdl_pointer = 6;
	m->pdl[6] = 0x66;
	put(m, 10, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP) |
	                                     dest_f(LM_CADR_DEST_C_PDL_BUFFER_POINTER)));
	step_ok(m);
	LM_CHECK(m->pdl_pointer == 5 && m->pdl[5] == 0x66);
}

LM_TEST(cadr_step_destinations_write_m_and_a_as_their_select_bits_say_usim_default)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = 40;
	m->a_memory[2] = 2;
	put(m, 10, alu(LM_CADR_ALU_ADD, F(M_ADDRESS, 1) | F(A_SOURCE, 2) | F(DEST_M_ADDRESS, 3)));
	put(m, 11, alu(LM_CADR_ALU_SETO, dest_a(4)));
	put(m, 12, alu(LM_CADR_ALU_SETO, 0));
	for (int i = 0; i < 3; i++)
		step_ok(m);
	LM_CHECK(m->m_memory[3] == 42 && m->a_memory[3] == 42);
	LM_CHECK(m->a_memory[4] == ONES && m->m_memory[4] == 0);
	LM_CHECK(m->m_memory[0] == ONES && m->a_memory[0] == ONES);
}

/*
 * 2.3, 4.2, 7.8 (contract section 14): TV-DRAW-CHAR at 22404-22405 for a
 * font of raster width 32. The ALU word writes M-Q (0) minus A location
 * 576 (040) to OA-REG-LOW; the BYTE word 600111001110000, an LDB of M
 * location 22 into M location 22, then executes as 600111377777740: a
 * DPB of length 32 into A location 1777, with bits 25 and 24 set. Its
 * misc field is 3, so LC sets the rotation (6.1): LC 2, in halfwords,
 * gives rotation 0 and the mask of all 32 bits, so O is M location 22.
 */
LM_TEST(cadr_step_oa_built_dest_with_bits_25_and_24_writes_a_at_bits_23_to_14)
{
	const uint32_t x = UINT32_C(0x12345678);
	lm_cadr_t *m = machine_at(022404);

	m->interrupt_control = 0; /* bit 29 clear: halfwords */
	m->lc = 2;
	m->m_memory[3] = 0; /* M-Q */
	m->a_memory[0576] = 040;
	m->m_memory[022] = x;
	m->a_memory[022] = x;
	put(m, 022404, alu(LM_CADR_ALU_M_A_1, F(CARRY_IN, 1) | F(M_ADDRESS, 3) | F(A_SOURCE, 0576) |
	                                          dest_f(LM_CADR_DEST_OA_REG_LOW)));
	put(m, 022405, UINT64_C(0600111001110000));
	step_ok(m);
	LM_CHECK(m->pending.oa == UINT64_C(0377777740));
	step_ok(m);
	LM_CHECK(m->opc[0] == 022405 && m->upc == 022406);
	LM_CHECK(m->a_memory[01777] == x && m->pending.oa == 0);
	LM_CHECK(m->m_memory[022] == x && m->a_memory[022] == x);
	/* The bits 23-14 as dest_m_address and dest_functional name are not written. */
	LM_CHECK(m->m_memory[037] == 0 && m->a_memory[037] == 0);
}

LM_TEST(cadr_step_dest_with_bits_25_and_24_writes_only_a_at_dest_a_address)
{
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETO, dest_a(1) | F(DEST_UNUSED_24, 1)));
	step_ok(m);
	LM_CHECK(m->a_memory[1] == ONES && m->m_memory[1] == 0);
	LM_CHECK(stub.count == 0);
}

LM_TEST(cadr_step_alu_word_updates_q_before_writing_its_destination)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = 9;
	put(m, 10, alu(LM_CADR_ALU_SETM, F(M_ADDRESS, 1) | F(Q_CONTROL, LM_CADR_QCTL_LOAD_Q) |
	                                     F(DEST_M_ADDRESS, 2)));
	step_ok(m);
	LM_CHECK(m->q == 9 && m->m_memory[2] == 9);
}

LM_TEST(cadr_step_memory_and_bus_reset_destinations_go_to_the_bus)
{
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_READ) | F(DEST_M_ADDRESS, 1)));
	put(m, 11, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_MD_WRITE_MAP)));
	put(m, 12, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_INTERRUPT_CONTROL)));
	put(m, 13, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA)));
	for (int i = 0; i < 4; i++)
		step_ok(m);
	/* MD-WRITE-MAP loaded MD in step 11; the read of step 10 replaced it (8.4). */
	LM_CHECK(m->vma == ONES && m->md == 0 && m->m_memory[1] == ONES);
	LM_CHECK(stub.count == 3 && stub.made[0] == LM_CADR_REQUEST_READ &&
	         stub.made[1] == LM_CADR_REQUEST_MAP_WRITE &&
	         stub.made[2] == LM_CADR_REQUEST_BUS_RESET);
}

LM_TEST(cadr_step_an_access_stop_lets_the_step_finish_then_stops)
{
	lm_cadr_t *m = machine_at(10);

	/* 8.12: the step goes on, steps 8 to 11 included, then stops. */
	stub.result[LM_CADR_REQUEST_WRITE] = LM_CADR_BUS_UNIMPLEMENTED;
	m->pending.cs_write_due = true;
	m->pending.cs_write_address = 30;
	m->pending.cs_write_word = 0x77;
	m->spc_pointer = 1;
	m->spc[1] = 300;
	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_WRITE) | F(DEST_M_ADDRESS, 2) |
	                                    F(POPJ, 1)));
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(stop.status == LM_CADR_UNIMPLEMENTED && stop.cause == LM_CADR_CAUSE_ACCESS);
	LM_CHECK(stop.request == LM_CADR_REQUEST_WRITE && stop.access.address == 0100 &&
	         stop.access.write);
	LM_CHECK(stop.upc == 10 && (stop.word >> LM_CADR_F_POPJ_POS & 1u) == 1);
	LM_CHECK(m->m_memory[2] == ONES && m->pending.unpc == 300 && m->counts.steps == 1);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 30) == 0x77 && !m->pending.cs_write_due);
}

LM_TEST(cadr_step_an_access_stop_reports_the_first_of_two_cycles)
{
	lm_cadr_t *m = machine_at(10);

	/* A map DISPATCH that advances the stream reads the map, then fetches. */
	stub.result[LM_CADR_REQUEST_MAP_LEVEL_2] = LM_CADR_BUS_UNIMPLEMENTED;
	stub.result[LM_CADR_REQUEST_READ] = LM_CADR_BUS_UNIMPLEMENTED;
	m->need_fetch = true;
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_BRANCH, 0, 300));
	put(m, 10, dispatch(0x10, F(DISPATCH_ADVANCE_STREAM, 1) | F(DISPATCH_MAP, 1)));
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(stub.count == 2 && stop.access.address == 0100 && !stop.access.write);
	LM_CHECK(stop.request == LM_CADR_REQUEST_MAP_LEVEL_2 && m->pending.unpc == 300);
}

LM_TEST(cadr_step_an_access_stop_in_a_halting_step_sets_the_halt_flag)
{
	lm_cadr_t *m = machine_at(10);

	/* The advance due at the end of the halting step fetches (10.2). */
	stub.result[LM_CADR_REQUEST_READ] = LM_CADR_BUS_UNIMPLEMENTED;
	m->need_fetch = true;
	m->pending.advance_due = true;
	put(m, 10, jump(LM_CADR_XFER_BRANCH, 0, 300) | F(MISC, LM_CADR_MISC_HALT_CONS));
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED && stop.cause == LM_CADR_CAUSE_ACCESS);
	LM_CHECK(m->halted && m->pending.unpc == 300 && stub.count == 1);
}

LM_TEST(cadr_step_a_read_word_is_put_in_flight_by_the_step_and_a_stopped_read_puts_none)
{
	lm_cadr_t *m = machine_at(10);

	stub.answer[LM_CADR_REQUEST_READ] = 0x99;
	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_READ)));
	step_ok(m);
	LM_CHECK(m->pending.md_due == 2 && m->pending.md_word == 0x99 && m->md == 0);
	step_ok(m);
	LM_CHECK(m->md == 0);
	step_ok(m);
	LM_CHECK(m->md == 0x99 && m->pending.md_due == 0);

	m = machine_at(10);
	stub.result[LM_CADR_REQUEST_READ] = LM_CADR_BUS_UNIMPLEMENTED;
	stub.answer[LM_CADR_REQUEST_READ] = 0x99;
	m->pending.md_due = 2;
	m->pending.md_word = 0x55;
	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_READ)));
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(m->pending.md_due == 1 && m->pending.md_word == 0x55);
}

LM_TEST(cadr_step_a_fault_ends_the_step_at_once)
{
	lm_cadr_t *m = machine_at(10);

	stub.result[LM_CADR_REQUEST_READ] = LM_CADR_BUS_FAULT;
	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_READ) | F(DEST_M_ADDRESS, 2)));
	LM_CHECK(step(m) == LM_CADR_FAULT);
	LM_CHECK(stop.cause == LM_CADR_CAUSE_ACCESS && stop.request == LM_CADR_REQUEST_READ);
	LM_CHECK(m->m_memory[2] == 0 && m->counts.steps == 0);
	/* The step itself records the terminal stop, whoever called it. */
	LM_CHECK(memcmp(&m->stopped, &stop, sizeof stop) == 0);
}

LM_TEST(cadr_step_map_data_source_asks_the_bus)
{
	lm_cadr_t *m = machine_at(10);

	stub.answer[LM_CADR_REQUEST_MAP_DATA] = 0x1234;
	put(m, 10, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_MEMORY_MAP_DATA) | F(DEST_M_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->m_memory[1] == 0x1234 && stub.made[0] == LM_CADR_REQUEST_MAP_DATA);
}

/* 6.1: the rotation count modified by LC */

static uint32_t
ldb_with_lc(bool byte_mode, uint32_t lc, uint32_t length_minus_1)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = UINT32_C(0x44332211);
	m->lc = lc;
	m->interrupt_control = byte_mode ? UINT32_C(1) << LM_CADR_IC_BYTE_MODE_POS : 0;
	put(m, 10, F(OPCODE, LM_CADR_CLASS_BYTE) | F(BYTE_MODE, LM_CADR_BYTE_MODE_LDB) |
	               F(BYTE_LENGTH_MINUS_1, length_minus_1) | F(M_ADDRESS, 1) |
	               F(MISC, LM_CADR_MISC_INSTRUCTION_STREAM) | F(DEST_M_ADDRESS, 2));
	step_ok(m);
	return m->m_memory[2];
}

LM_TEST(cadr_step_misc_3_selects_the_stream_unit_lc_names_usim_default)
{
	LM_CHECK(ldb_with_lc(false, 0, 15) == 0x4433);
	LM_CHECK(ldb_with_lc(false, 2, 15) == 0x2211);
	LM_CHECK(ldb_with_lc(true, 0, 7) == 0x11);
	LM_CHECK(ldb_with_lc(true, 1, 7) == 0x22);
	LM_CHECK(ldb_with_lc(true, 2, 7) == 0x33);
	LM_CHECK(ldb_with_lc(true, 3, 7) == 0x44);
}

LM_TEST(cadr_step_misc_3_modifies_a_dispatch_but_not_a_jump_usim_default)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = UINT32_C(1) << 16;
	set_dmem(m, 0x41, dmem(LM_CADR_XFER_BRANCH, 0, 77));
	put(m, 10, dispatch(0x40, F(M_ADDRESS, 1) | F(DISPATCH_LENGTH, 1) |
	                              F(MISC, LM_CADR_MISC_INSTRUCTION_STREAM)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 77);

	m = machine_at(10);
	m->m_memory[1] = 1;
	put(m, 10, F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_NEW_PC, 77) | F(M_ADDRESS, 1) |
	               F(MISC, LM_CADR_MISC_INSTRUCTION_STREAM));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 77);
}

/* 7.3: JUMP */

static bool
jump_taken(lm_cadr_t *m, uint64_t word)
{
	put(m, m->upc, word);
	step_ok(m);
	return m->pending.unpc == 900;
}

LM_TEST(cadr_step_jump_bit_test_rotates_m_by_the_test_field)
{
	lm_cadr_t *m = machine_at(10);
	uint64_t bit_test = F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_NEW_PC, 900) | F(M_ADDRESS, 1);

	m->m_memory[1] = UINT32_C(0x80000000);
	LM_CHECK(!jump_taken(m, bit_test));
	m = machine_at(10);
	m->m_memory[1] = UINT32_C(0x80000000);
	LM_CHECK(jump_taken(m, bit_test | F(JUMP_TEST, 1)));
	m = machine_at(10);
	m->m_memory[1] = UINT32_C(0x80000000);
	LM_CHECK(!jump_taken(m, bit_test | F(JUMP_TEST, 1) | F(JUMP_INVERT, 1)));
}

static bool
compare(uint32_t test, uint32_t m_value, uint32_t a_value)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = m_value;
	m->a_memory[2] = a_value;
	return jump_taken(m, jump_if(test, F(M_ADDRESS, 1) | F(A_SOURCE, 2)));
}

LM_TEST(cadr_step_jump_comparisons_are_signed_usim_default)
{
	uint32_t lt = LM_CADR_JCOND_JUMP_LESS_THAN, le = LM_CADR_JCOND_JUMP_LESS_OR_EQUAL;
	uint32_t min = UINT32_C(0x80000000), max = UINT32_C(0x7fffffff);

	LM_CHECK(compare(lt, min, max) && !compare(lt, max, min));
	LM_CHECK(compare(lt, ONES, 0) && !compare(lt, 0, ONES) && !compare(lt, 5, 5));
	LM_CHECK(compare(le, 5, 5) && compare(le, min, max) && !compare(le, max, min));
	LM_CHECK(compare(LM_CADR_JCOND_JUMP_EQUAL, 5, 5) && !compare(LM_CADR_JCOND_JUMP_EQUAL, 5, 6));
}

LM_TEST(cadr_step_jump_page_fault_interrupt_and_sequence_break_conditions_usim_default)
{
	uint32_t c4 = LM_CADR_JCOND_JUMP_ON_PAGE_FAULT;
	uint32_t c5 = LM_CADR_JCOND_JUMP_ON_PAGE_FAULT_OR_INTERRUPT_PENDING;
	uint32_t c6 = LM_CADR_JCOND_JUMP_ON_PAGE_FAULT_OR_INTERRUPT_PENDING_OR_SEQUENCE_BREAK;
	uint32_t enable = UINT32_C(1) << LM_CADR_IC_INTERRUPT_ENABLE_POS;
	uint32_t sb = UINT32_C(1) << LM_CADR_IC_SEQUENCE_BREAK_POS;
	lm_cadr_t *m = machine_at(10);

	LM_CHECK(!jump_taken(m, jump_if(c4, 0)));
	m = machine_at(10);
	m->page_fault = true;
	LM_CHECK(jump_taken(m, jump_if(c4, 0)));
	m = machine_at(10);
	m->page_fault = true;
	LM_CHECK(jump_taken(m, jump_if(c6, 0)));

	/* A request counts only with interrupt enable, which alone asks. */
	m = machine_at(10);
	stub.answer[LM_CADR_REQUEST_INTERRUPT] = 1;
	LM_CHECK(!jump_taken(m, jump_if(c5, 0)) && stub.count == 0);
	m = machine_at(10);
	stub.answer[LM_CADR_REQUEST_INTERRUPT] = 1;
	m->interrupt_control = enable;
	LM_CHECK(jump_taken(m, jump_if(c5, 0)) && stub.made[0] == LM_CADR_REQUEST_INTERRUPT);
	m = machine_at(10);
	m->interrupt_control = enable;
	LM_CHECK(!jump_taken(m, jump_if(c5, 0)) && stub.count == 1);

	/* The sequence break counts for condition 6 only, whatever bit 27 is. */
	m = machine_at(10);
	m->interrupt_control = sb;
	LM_CHECK(!jump_taken(m, jump_if(c5, 0)));
	m = machine_at(10);
	m->interrupt_control = sb;
	LM_CHECK(jump_taken(m, jump_if(c6, 0)) && stub.count == 0);
}

LM_TEST(cadr_step_jump_branch_with_n_inhibits_the_next_word)
{
	lm_cadr_t *m = machine_at(10);
	static const uint32_t pcs[] = {10, 11, 50};
	static const bool inhibited[] = {false, true, false};

	put(m, 10, jump(LM_CADR_XFER_BRANCH, 1, 50));
	check_trace(m, pcs, inhibited, COUNT(pcs));
}

LM_TEST(cadr_step_jump_return_with_n_inhibits_after_the_pop)
{
	lm_cadr_t *m = machine_at(10);

	m->spc_pointer = 1;
	m->spc[1] = 300;
	put(m, 10, jump(LM_CADR_XFER_RETURN, 1, 77));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 300 && m->pending.inhibit && m->spc_pointer == 0);
}

LM_TEST(cadr_step_popj_returns_after_alu_and_untaken_jump_but_not_taken_jump_usim_default)
{
	static const uint32_t pcs[] = {70, 71, 300};
	static const bool inhibited[] = {false, false, false};
	lm_cadr_t *m = machine_at(70);

	m->spc_pointer = 1;
	m->spc[1] = 300;
	put(m, 70, alu(LM_CADR_ALU_SETO, dest_a(5) | F(POPJ, 1)));
	check_trace(m, pcs, inhibited, COUNT(pcs));

	m = machine_at(70);
	m->spc_pointer = 1;
	m->spc[1] = 300;
	put(m, 70, jump_if(LM_CADR_JCOND_JUMP_EQUAL, F(JUMP_INVERT, 1) | F(POPJ, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 300 && m->spc_pointer == 0);

	m = machine_at(70);
	m->spc_pointer = 1;
	m->spc[1] = 300;
	put(m, 70, jump(LM_CADR_XFER_BRANCH, 0, 50) | F(POPJ, 1));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 50 && m->spc_pointer == 1);
}

/* 7.2, 7.9: call and return */

LM_TEST(cadr_step_call_without_n_returns_past_the_next_word)
{
	static const uint32_t pcs[] = {100, 101, 500, 501, 102};
	static const bool inhibited[] = {false, false, false, false, false};
	lm_cadr_t *m = machine_at(100);

	put(m, 100, jump(LM_CADR_XFER_CALL, 0, 500));
	put(m, 500, jump(LM_CADR_XFER_RETURN, 0, 0));
	check_trace(m, pcs, inhibited, COUNT(pcs));
	LM_CHECK(m->spc_pointer == 0 && m->spc[1] == 102);
}

LM_TEST(cadr_step_call_with_n_returns_to_the_inhibited_word)
{
	static const uint32_t pcs[] = {100, 101, 500, 501, 101};
	static const bool inhibited[] = {false, true, false, false, false};
	lm_cadr_t *m = machine_at(100);

	put(m, 100, jump(LM_CADR_XFER_CALL, 1, 500));
	put(m, 500, jump(LM_CADR_XFER_RETURN, 0, 0));
	check_trace(m, pcs, inhibited, COUNT(pcs));
	LM_CHECK(m->spc_pointer == 0 && m->spc[1] == 101);
}

LM_TEST(cadr_step_call_with_n_at_the_wrap_pushes_a_14_bit_address_usim_default)
{
	lm_cadr_t *m = machine_at(16382);

	put(m, 16382, jump(LM_CADR_XFER_CALL, 1, 50));
	step_ok(m);
	LM_CHECK(m->spc[1] == 16383 && m->pending.unpc == 50 && m->pending.inhibit);

	/* The word has no software bits, so the return does not advance the stream. */
	put(m, 50, jump(LM_CADR_XFER_RETURN, 0, 0));
	step_ok(m);
	step_ok(m);
	LM_CHECK(m->lc == 0 && m->pending.unpc == 16383);
}

LM_TEST(cadr_step_return_with_bit_14_sets_bit_1_when_the_advance_it_makes_due_will_not_fetch)
{
	for (uint32_t started = 0; started < 2; started++) {
		lm_cadr_t *m = machine_at(10);

		m->need_fetch = started != 0;
		m->lc = 0x40;
		m->spc_pointer = 1;
		m->spc[1] = (UINT32_C(0x1f) << 14) | 0x100;
		put(m, 10, jump(LM_CADR_XFER_RETURN, 0, 0));
		step_ok(m);
		LM_CHECK(m->pending.unpc == (started ? 0x100u : 0x102u));
		LM_CHECK(m->pending.advance_due && stub.count == 0 && m->lc == 0x40);
		step_ok(m);
		LM_CHECK(!m->pending.advance_due && stub.count == started && m->lc == 0x42);
	}
}

/* 10.2: the advance */

/*
 * One return through a main-loop address and the step after it, which
 * makes the advance; the advance's LC and need-fetch.
 */
static lm_cadr_t *
advance_from(bool bytes, uint32_t lc, bool need_fetch)
{
	lm_cadr_t *m = machine_at(10);

	m->interrupt_control = bytes ? UINT32_C(1) << LM_CADR_IC_BYTE_MODE_POS : 0;
	m->lc = lc;
	m->need_fetch = need_fetch;
	m->vma = UINT32_C(0xff000000);
	m->spc_pointer = 1;
	m->spc[1] = (UINT32_C(1) << 14) | 0x100;
	put(m, 10, jump(LM_CADR_XFER_RETURN, 0, 0));
	step_ok(m);
	step_ok(m);
	return m;
}

LM_TEST(cadr_step_advance_fetches_the_word_lc_was_at_when_need_fetch_is_set_usim_default)
{
	lm_cadr_t *m = advance_from(false, 0x1234, true);

	LM_CHECK(m->lc == 0x1236 && !m->need_fetch);
	LM_CHECK(stub.count == 1 && stub.made[0] == LM_CADR_REQUEST_READ);
	LM_CHECK(stub.vma[0] == 0x48d && m->vma == 0x48d);

	m = advance_from(false, 0x1236, false);
	LM_CHECK(m->lc == 0x1238 && m->need_fetch && stub.count == 0 && m->vma == 0xff000000);
}

LM_TEST(cadr_step_advance_steps_by_bytes_in_byte_mode_and_wraps_usim_default)
{
	lm_cadr_t *m = advance_from(true, 2, false);

	LM_CHECK(m->lc == 3 && !m->need_fetch);
	m = advance_from(true, 3, false);
	LM_CHECK(m->lc == 4 && m->need_fetch);
	m = advance_from(false, 0x3fffffe, false);
	LM_CHECK(m->lc == 0 && m->need_fetch && m->interrupt_control == 0);
}

/* 10.2: the advance a main-loop return makes due, at the end of the next step */

#define MAIN_LOOP (UINT32_C(1) << 14)
#define BYTE_MODE (UINT32_C(1) << LM_CADR_IC_BYTE_MODE_POS)

/* A machine at 10 whose returns pop the main-loop addresses targets[0], [1], ... */
static lm_cadr_t *
returning_machine(uint32_t lc, bool need_fetch, const uint32_t *targets, uint32_t count)
{
	lm_cadr_t *m = machine_at(10);

	m->lc = lc;
	m->need_fetch = need_fetch;
	m->spc_pointer = count;
	for (uint32_t i = 0; i < count; i++)
		m->spc[count - i] = MAIN_LOOP | targets[i];
	return m;
}

#define ONE_RETURN(target) ((const uint32_t[]){target}), 1

LM_TEST(cadr_step_due_advance_follows_the_delayed_word_of_a_return_without_n)
{
	lm_cadr_t *m = returning_machine(0x1234, true, ONE_RETURN(0x100));

	/* A cons read; a return; in its delay slot M 5 = VMA + 1. */
	stub.answer[LM_CADR_REQUEST_READ] = 0x111;
	m->m_memory[1] = 0x2000;
	m->a_memory[2] = 1;
	put(m, 10, alu(LM_CADR_ALU_SETM, F(M_ADDRESS, 1) | dest_f(LM_CADR_DEST_VMA_START_READ)));
	put(m, 11, jump(LM_CADR_XFER_RETURN, 0, 0));
	put(m, 12, alu(LM_CADR_ALU_ADD, msrc(LM_CADR_MSRC_VMA) | F(A_SOURCE, 2) | F(DEST_M_ADDRESS, 5)));
	step_ok(m);
	step_ok(m);
	LM_CHECK(m->pending.advance_due && m->lc == 0x1234 && m->need_fetch && stub.count == 1);
	LM_CHECK(m->pending.unpc == 0x100 && m->vma == 0x2000);
	step_ok(m);
	LM_CHECK(m->m_memory[5] == 0x2001 && m->md == 0x111 && !m->pending.advance_due);
	LM_CHECK(m->lc == 0x1236 && !m->need_fetch && m->upc == 0x100);
	LM_CHECK(stub.count == 2 && stub.vma[1] == 0x48d && m->vma == 0x48d);
}

LM_TEST(cadr_step_due_advance_step_reads_md_a_read_before_the_return_delivered)
{
	lm_cadr_t *m = returning_machine(0x40, true, ONE_RETURN(0x100));

	stub.answer[LM_CADR_REQUEST_READ] = 0x333;
	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_READ)));
	put(m, 11, jump(LM_CADR_XFER_RETURN, 0, 0));
	put(m, 12, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_READ_MEMORY_DATA) | F(DEST_M_ADDRESS, 6)));
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(m->m_memory[6] == 0x333 && m->lc == 0x42 && m->upc == 0x100);
	LM_CHECK(stub.count == 2 && stub.vma[1] == 0x10 && m->vma == 0x10);
}

LM_TEST(cadr_step_due_advance_step_reads_lc_as_the_return_left_it)
{
	lm_cadr_t *m = returning_machine(0x40, true, ONE_RETURN(0x100));

	put(m, 10, jump(LM_CADR_XFER_RETURN, 0, 0));
	put(m, 11, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_LOCATION_COUNTER) | F(DEST_M_ADDRESS, 6)));
	step_ok(m);
	step_ok(m);
	LM_CHECK((m->m_memory[6] & LM_CADR_LC_MASK) == 0x40 && (m->m_memory[6] >> 31) == 1);
	LM_CHECK(m->lc == 0x42 && !m->need_fetch);
}

LM_TEST(cadr_step_due_advance_is_made_in_the_inhibited_step_after_a_return_with_n)
{
	lm_cadr_t *m = returning_machine(0x1234, true, ONE_RETURN(0x100));

	/* The inhibited word writes LC; it has no effect, so nothing stops. */
	put(m, 10, jump(LM_CADR_XFER_RETURN, 1, 0));
	put(m, 11, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_LOCATION_COUNTER)));
	step_ok(m);
	LM_CHECK(m->pending.advance_due && m->pending.inhibit && m->lc == 0x1234 && stub.count == 0);
	step_ok(m);
	LM_CHECK(!m->pending.advance_due && m->lc == 0x1236 && !m->need_fetch && m->upc == 0x100);
	LM_CHECK(stub.count == 1 && stub.made[0] == LM_CADR_REQUEST_READ && m->vma == 0x48d);
}

LM_TEST(cadr_step_due_advance_fetch_replaces_a_vma_the_step_wrote)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.advance_due = true;
	m->lc = 0x1234;
	m->need_fetch = true;
	m->m_memory[1] = 0x777;
	put(m, 10, alu(LM_CADR_ALU_SETM, F(M_ADDRESS, 1) | dest_f(LM_CADR_DEST_VMA)));
	step_ok(m);
	LM_CHECK(m->vma == 0x48d && stub.count == 1 && stub.vma[0] == 0x48d && m->lc == 0x1236);
}

LM_TEST(cadr_step_due_advance_and_a_dispatch_advance_are_one_advance)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.advance_due = true;
	m->lc = 8;
	m->need_fetch = true;
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_BRANCH, 0, 60));
	put(m, 10, dispatch(0x10, F(DISPATCH_ADVANCE_STREAM, 1)));
	step_ok(m);
	LM_CHECK(m->lc == 10 && !m->need_fetch && stub.count == 1 && !m->pending.advance_due);
}

LM_TEST(cadr_step_dispatch_advance_returning_to_the_main_loop_decides_bit_1_before_it)
{
	lm_cadr_t *m = returning_machine(6, false, ONE_RETURN(0x100));

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_RETURN, 0, 0));
	put(m, 10, dispatch(0x10, F(DISPATCH_ADVANCE_STREAM, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 0x102 && m->lc == 8 && m->need_fetch && m->pending.advance_due);
	LM_CHECK(stub.count == 0);
	step_ok(m);
	LM_CHECK(m->lc == 10 && !m->need_fetch && !m->pending.advance_due);
	LM_CHECK(stub.count == 1 && stub.vma[0] == 2 && m->vma == 2);
}

LM_TEST(cadr_step_two_main_loop_returns_in_a_row_make_two_advances)
{
	lm_cadr_t *m = returning_machine(6, false, (const uint32_t[]){0x100, 0x200}, 2);

	put(m, 10, jump(LM_CADR_XFER_RETURN, 0, 0));
	put(m, 11, jump(LM_CADR_XFER_RETURN, 0, 0));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 0x102 && m->lc == 6 && m->pending.advance_due);
	/* Bit 1 from need-fetch before the advance this step makes. */
	step_ok(m);
	LM_CHECK(m->pending.unpc == 0x202 && m->lc == 8 && m->need_fetch && m->pending.advance_due);
	LM_CHECK(stub.count == 0);
	step_ok(m);
	LM_CHECK(m->opc[0] == 0x102 && m->lc == 10 && !m->need_fetch && !m->pending.advance_due);
	LM_CHECK(stub.count == 1 && stub.vma[0] == 2);
}

LM_TEST(cadr_step_due_advance_counts_in_the_unit_byte_mode_gave_as_the_step_began)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.advance_due = true;
	m->lc = 2;
	m->m_memory[1] = BYTE_MODE;
	put(m, 10, alu(LM_CADR_ALU_SETM, F(M_ADDRESS, 1) | dest_f(LM_CADR_DEST_INTERRUPT_CONTROL)));
	step_ok(m);
	LM_CHECK(m->interrupt_control == BYTE_MODE && m->lc == 4 && m->need_fetch && stub.count == 0);
}

LM_TEST(cadr_step_due_advance_fetch_replaces_the_read_of_the_returning_word)
{
	lm_cadr_t *m = returning_machine(0x1234, true, ONE_RETURN(0x100));

	stub.answer[LM_CADR_REQUEST_READ] = 0x111;
	m->m_memory[1] = 0x2000;
	put(m, 10, alu(LM_CADR_ALU_SETM, F(M_ADDRESS, 1) | dest_f(LM_CADR_DEST_VMA_START_READ) |
	                                     F(POPJ, 1)));
	step_ok(m);
	LM_CHECK(stub.count == 1 && m->vma == 0x2000 && m->pending.md_due == 2);
	LM_CHECK(m->pending.md_word == 0x111 && m->pending.advance_due && m->pending.unpc == 0x100);
	stub.answer[LM_CADR_REQUEST_READ] = 0x222;
	step_ok(m);
	LM_CHECK(stub.count == 2 && m->vma == 0x48d && m->pending.md_due == 2);
	LM_CHECK(m->pending.md_word == 0x222 && m->md == 0);
	step_ok(m);
	LM_CHECK(m->md == 0 && m->pending.md_due == 1);
	step_ok(m);
	LM_CHECK(m->md == 0x222 && m->pending.md_due == 0);
}

LM_TEST(cadr_step_due_advance_stops_an_lc_write_and_a_cycle_while_need_fetch_is_set)
{
	const struct {
		uint64_t word;
		bool need_fetch;
	} cases[] = {
	    {alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_LOCATION_COUNTER)), false},
	    {alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_LOCATION_COUNTER)), true},
	    {alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_READ)), true},
	    {alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_MD_START_READ)), true},
	    {alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_WRITE)), true},
	    {alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_MD_START_WRITE)), true},
	    /* A BYTE word, and a source that pops the PDL buffer: still no effect. */
	    {F(OPCODE, LM_CADR_CLASS_BYTE) | F(BYTE_MODE, LM_CADR_BYTE_MODE_LDB) |
	         dest_f(LM_CADR_DEST_LOCATION_COUNTER), false},
	    {alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP) |
	                               dest_f(LM_CADR_DEST_VMA_START_READ)), true},
	};

	for (size_t i = 0; i < COUNT(cases); i++) {
		lm_cadr_t *m = busy_machine();

		m->pending.advance_due = true;
		m->pending.oa = 1;
		m->lc = 8;
		m->need_fetch = cases[i].need_fetch;
		check_stops_unchanged(m, cases[i].word, LM_CADR_CAUSE_DUE_ADVANCE);
		LM_CHECK(stub.count == 0);
	}
}

LM_TEST(cadr_step_due_advance_allows_a_cycle_when_it_does_not_fetch)
{
	static const uint32_t starts[] = {LM_CADR_DEST_VMA_START_READ, LM_CADR_DEST_VMA_START_WRITE};

	for (size_t i = 0; i < COUNT(starts); i++) {
		lm_cadr_t *m = machine_at(10);

		m->pending.advance_due = true;
		m->lc = 6;
		put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(starts[i])));
		step_ok(m);
		LM_CHECK(stub.count == 1 && m->vma == ONES && m->lc == 8 && m->need_fetch);
	}
}

LM_TEST(cadr_step_due_advance_allows_an_a_memory_write_whose_bits_name_lc)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.advance_due = true;
	m->lc = 6;
	put(m, 10, alu(LM_CADR_ALU_SETO, dest_a(LM_CADR_DEST_LOCATION_COUNTER)));
	step_ok(m);
	LM_CHECK(m->a_memory[LM_CADR_DEST_LOCATION_COUNTER] == ONES && m->lc == 8);
}

LM_TEST(cadr_step_inhibited_dispatch_makes_no_advance_of_its_own)
{
	lm_cadr_t *m = machine_at(10);

	m->lc = 8;
	m->need_fetch = true;
	m->pending.inhibit = true;
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_BRANCH, 0, 60));
	put(m, 10, dispatch(0x10, F(DISPATCH_ADVANCE_STREAM, 1)));
	step_ok(m);
	LM_CHECK(m->lc == 8 && m->need_fetch && stub.count == 0 && m->pending.unpc == 12);
}

LM_TEST(cadr_step_boot_signal_clears_a_due_advance)
{
	lm_cadr_t *m = machine_at(10);
	uint32_t keyboard_word = 0;

	m->pending.advance_due = true;
	m->need_fetch = true;
	LM_CHECK(lm_cadr_boot_signal(m, LM_CADR_BOOT_COLD, &keyboard_word));
	LM_CHECK(!m->pending.advance_due);
	step_ok(m);
	LM_CHECK(m->lc == 0 && stub.count == 0);
}

/* 7.4: DISPATCH */

LM_TEST(cadr_step_dispatch_own_address_call_returns_to_the_dispatch_usim_default)
{
	static const uint32_t pcs[] = {200, 201, 600, 601, 200};
	static const bool inhibited[] = {false, true, false, false, false};
	lm_cadr_t *m = machine_at(200);

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_CALL, 1, 600));
	put(m, 200, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	put(m, 600, jump(LM_CADR_XFER_RETURN, 0, 0));
	check_trace(m, pcs, inhibited, COUNT(pcs));
	LM_CHECK(m->spc_pointer == 1 && m->spc[1] == 200);
}

LM_TEST(cadr_step_dispatch_own_address_fall_through_refetches_the_inhibited_word_usim_default)
{
	static const uint32_t pcs[] = {200, 201, 201, 202};
	static const bool inhibited[] = {false, true, false, false};
	lm_cadr_t *m = machine_at(200);

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_FALL_THROUGH, 1, 600));
	put(m, 200, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	check_trace(m, pcs, inhibited, COUNT(pcs));
}

LM_TEST(cadr_step_dispatch_own_address_without_n_changes_nothing_usim_default)
{
	lm_cadr_t *m = machine_at(200);

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_CALL, 0, 600));
	put(m, 200, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->spc[1] == 202 && !m->pending.inhibit);
}

LM_TEST(cadr_step_dispatch_own_address_at_the_wrap_reduces_modulo_16384_usim_default)
{
	lm_cadr_t *m = machine_at(16382);

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_CALL, 1, 60));
	put(m, 16382, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->spc[1] == 16382 && m->pending.unpc == 60);

	m = machine_at(16383);
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_CALL, 1, 60));
	put(m, 16383, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->spc[1] == 16383 && m->pending.unpc == 60);

	m = machine_at(16382);
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_FALL_THROUGH, 1, 60));
	put(m, 16382, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 16383 && m->pending.inhibit);
}

LM_TEST(cadr_step_dispatch_map_bit_is_ored_into_address_bit_0_usim_default)
{
	static const struct {
		uint32_t map, m_bit, entry, target;
	} cases[] = {
	    {0, 0, UINT32_C(3) << 18, 70}, {1, 0, UINT32_C(1) << 18, 71},
	    {1, 0, UINT32_C(1) << 19, 70}, {2, 0, UINT32_C(1) << 19, 71},
	    {2, 0, UINT32_C(1) << 18, 70}, {3, 0, UINT32_C(1) << 18, 71},
	    {3, 0, UINT32_C(1) << 19, 71}, {3, 0, 0, 70},
	    {1, 1, 0, 71},                 {1, 1, UINT32_C(1) << 18, 71},
	};

	for (size_t i = 0; i < COUNT(cases); i++) {
		lm_cadr_t *m = machine_at(10);

		m->m_memory[1] = cases[i].m_bit;
		stub.answer[LM_CADR_REQUEST_MAP_LEVEL_2] = cases[i].entry;
		set_dmem(m, 0x20, dmem(LM_CADR_XFER_BRANCH, 0, 70));
		set_dmem(m, 0x21, dmem(LM_CADR_XFER_BRANCH, 0, 71));
		put(m, 10, dispatch(0x20, F(M_ADDRESS, 1) | F(DISPATCH_LENGTH, 1) |
		                              F(DISPATCH_MAP, cases[i].map)));
		step_ok(m);
		LM_CHECK(m->pending.unpc == cases[i].target);
		LM_CHECK(stub.count == (cases[i].map != 0 ? 1u : 0u));
	}
}

LM_TEST(cadr_step_dispatch_reads_m_before_loading_the_constant)
{
	lm_cadr_t *m = machine_at(10);

	m->dispatch_constant = 1;
	set_dmem(m, 0x31, dmem(LM_CADR_XFER_BRANCH, 0, 77));
	set_dmem(m, 0x35, dmem(LM_CADR_XFER_BRANCH, 0, 55));
	put(m, 10, dispatch(0x30, msrc(LM_CADR_MSRC_READ_I_ARG) | F(DISPATCH_LENGTH, 3) |
	                              F(DISPATCH_CONSTANT, 5)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 77 && m->dispatch_constant == 5);
}

LM_TEST(cadr_step_dispatch_advance_alters_no_return_address)
{
	lm_cadr_t *m = machine_at(10);

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_CALL, 0, 60));
	put(m, 10, dispatch(0x10, F(DISPATCH_ADVANCE_STREAM, 1)));
	m->need_fetch = true;
	m->lc = 8;
	step_ok(m);
	LM_CHECK(stub.count == 1 && stub.made[0] == LM_CADR_REQUEST_READ && m->lc == 10);
	LM_CHECK(m->spc[1] == 12 && m->pending.unpc == 60);
}

LM_TEST(cadr_step_dispatch_popj_is_cancelled_by_a_transfer_and_kept_by_fall_through_usim_default)
{
	lm_cadr_t *m = machine_at(10);

	/* RETURN: one pop, not two. */
	m->spc_pointer = 2;
	m->spc[1] = 111;
	m->spc[2] = 222;
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_RETURN, 0, 60));
	put(m, 10, dispatch(0x10, F(POPJ, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 222 && m->spc_pointer == 1);

	/* FALL-THROUGH with N: the POPJ returns and the N still inhibits. */
	m = machine_at(10);
	m->spc_pointer = 1;
	m->spc[1] = 111;
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_FALL_THROUGH, 1, 60));
	put(m, 10, dispatch(0x10, F(POPJ, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 111 && m->spc_pointer == 0 && m->pending.inhibit);
}

/* 7.7: the dispatch-memory write */

LM_TEST(cadr_step_dispatch_write_stores_a_at_the_plain_address_usim_default)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = ONES;
	m->a_memory[4] = UINT32_C(0xfffd5678);
	m->dispatch_constant = 9;
	put(m, 10, dispatch(0x40, F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM) | F(M_ADDRESS, 1) |
	                              F(A_SOURCE, 4) | F(DISPATCH_LENGTH, 7) |
	                              F(DISPATCH_ADVANCE_STREAM, 1) | F(DISPATCH_MAP, 3)));
	step_ok(m);
	LM_CHECK((*lm_cadr_dmem(m, 0x40)) == UINT32_C(0x15678));
	LM_CHECK((*lm_cadr_dmem(m, 0x47)) == 0);
	LM_CHECK(stub.count == 0 && m->dispatch_constant == 9 && m->lc == 0);
	LM_CHECK(m->pending.unpc == 12 && !m->pending.inhibit && m->spc_pointer == 0);
}

LM_TEST(cadr_step_dispatch_write_makes_a_due_advance_once)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.advance_due = true;
	m->lc = 8;
	m->need_fetch = true;
	put(m, 10, dispatch(0x40, F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM) | F(A_SOURCE, 4) |
	                              F(DISPATCH_ADVANCE_STREAM, 1)));
	step_ok(m);
	LM_CHECK(m->lc == 10 && !m->need_fetch && !m->pending.advance_due);
	LM_CHECK(stub.count == 1 && stub.vma[0] == 2);
}

/* 7.6, 7.9: the control-store write and the generation */

LM_TEST(cadr_step_control_store_write_is_stored_at_the_end_of_the_next_step_usim_default)
{
	lm_cadr_t *m = machine_at(300);
	uint64_t w = (UINT64_C(0x1234) << 32) | UINT32_C(0x89abcdef);
	uint64_t g;

	m->a_memory[4] = UINT32_C(0xabcd1234);
	m->m_memory[2] = UINT32_C(0x89abcdef);
	m->spc_pointer = 3;
	put(m, 300, jump(LM_CADR_XFER_WRITE_I_MEM, 1, 301) | F(A_SOURCE, 4) | F(M_ADDRESS, 2));
	put(m, 301, alu(LM_CADR_ALU_SETO, dest_a(10)));
	g = lm_cadr_fetch_generation(m->fetch);
	step_ok(m);
	LM_CHECK(m->pending.cs_write_due && m->pending.cs_write_address == 301);
	LM_CHECK(m->pending.cs_write_word == w);
	LM_CHECK(m->spc_pointer == 3 && m->spc[4] == 302 && measure.marks.spc_mark == 4);
	LM_CHECK(!m->pending.inhibit && m->pending.unpc == 302);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g);

	step_ok(m);
	LM_CHECK(m->a_memory[10] == ONES);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g + 1);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 301) == w && !m->pending.cs_write_due);
}

LM_TEST(cadr_step_control_store_write_is_stored_by_an_inhibited_step)
{
	lm_cadr_t *m = machine_at(10);

	m->pending.cs_write_due = true;
	m->pending.cs_write_address = 20;
	m->pending.cs_write_word = 0x77;
	m->pending.inhibit = true;
	step_ok(m);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 20) == 0x77);
	LM_CHECK(m->pending.cs_write_address == 0 && m->pending.cs_write_word == 0);
}

LM_TEST(cadr_step_prom_disable_change_completes_at_the_end_of_the_next_step_usim_default)
{
	static uint64_t prom[LM_CADR_PROM_WORDS];
	lm_cadr_t *m = machine_at(40);
	uint64_t g;

	prom[41] = alu(LM_CADR_ALU_SETO, dest_a(141));
	prom[42] = alu(LM_CADR_ALU_SETO, dest_a(142));
	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, COUNT(prom)));
	put(m, 40, alu(LM_CADR_ALU_SETZ, dest_f(LM_CADR_DEST_MD_START_WRITE)));
	put(m, 41, alu(LM_CADR_ALU_SETO, dest_a(41)));
	put(m, 42, alu(LM_CADR_ALU_SETO, dest_a(42)));
	stub.write_mode = true;
	g = lm_cadr_fetch_generation(m->fetch);

	step_ok(m); /* writes a mode register with PROM-disable clear */
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g);
	LM_CHECK(lm_cadr_fetch_prom_disable_due(m->fetch));
	step_ok(m); /* still fetched from the control store */
	LM_CHECK(m->a_memory[41] == ONES && m->a_memory[141] == 0);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g + 1);
	LM_CHECK(!lm_cadr_fetch_prom_disable_due(m->fetch));
	step_ok(m); /* from the PROM */
	LM_CHECK(m->a_memory[142] == ONES && m->a_memory[42] == 0);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g + 1);
}

LM_TEST(cadr_step_mode_write_in_the_completing_step_makes_a_new_change_due_usim_default)
{
	lm_cadr_t *m = machine_at(40);
	uint64_t g;

	/* A change due from the step before; this step writes bit 5 back. */
	lm_cadr_fetch_load_mode(m->fetch, 0, true);
	m->md = UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS;
	put(m, 40, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_READ_MEMORY_DATA) |
	                                     dest_f(LM_CADR_DEST_MD_START_WRITE)));
	stub.write_mode = true;
	g = lm_cadr_fetch_generation(m->fetch);
	step_ok(m);
	/* The PROM is now fetched, and the write's change back is due. */
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g + 1);
	LM_CHECK(lm_cadr_fetch_prom_disable_due(m->fetch));
	LM_CHECK(lm_cadr_fetch_mode(m->fetch) == (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS));
	put(m, 41, alu(LM_CADR_ALU_SETO, dest_a(41)));
	step_ok(m);
	LM_CHECK(m->a_memory[41] == 0);
}

/* 2.3: the stop check and the functional sources and destinations agree */

LM_TEST(cadr_step_stop_forms_s2_and_s4_refuse_exactly_the_undefined_codes)
{
	for (uint32_t code = 0; code < 32; code++) {
		lm_cadr_t *m = machine_at(10);
		uint32_t value;
		bool defined = code == LM_CADR_MSRC_MEMORY_MAP_DATA ||
		               lm_cadr_read_functional(m, code, &value) == LM_CADR_OK;

		m = machine_at(10);
		put(m, 10, alu(LM_CADR_ALU_SETM, msrc(code)));
		LM_CHECK((step(m) == LM_CADR_UNIMPLEMENTED) == !defined);
		LM_CHECK(defined || stop.cause == LM_CADR_CAUSE_S2_M_SOURCE);
	}
	for (uint32_t code = 0; code < 32; code++) {
		lm_cadr_t *m = machine_at(10);
		lm_cadr_request_t request;
		bool defined = lm_cadr_write_functional(m, code, 0, &request) == LM_CADR_OK;

		m = machine_at(10);
		put(m, 10, alu(LM_CADR_ALU_SETZ, dest_f(code)));
		LM_CHECK((step(m) == LM_CADR_UNIMPLEMENTED) == !defined);
		LM_CHECK(defined || stop.cause == LM_CADR_CAUSE_S4_DEST_FUNCTIONAL);
	}
}

/* 2.4: the marks of the other writers */

static uint64_t
h18_after(uint64_t write, uint64_t read)
{
	lm_cadr_t *m = machine_at(10);

	m->pdl_pointer = 4;
	m->pdl_index = 4;
	put(m, 10, write);
	put(m, 11, read);
	put(m, 20, read);
	step_ok(m);
	step_ok(m);
	return measure.h18;
}

LM_TEST(cadr_step_h18_marks_destinations_8_and_10_and_reads_5_and_1)
{
	uint64_t pdl_at_pointer = alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_C_PDL_BUFFER_POINTER));
	uint64_t pdl_at_index = alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_C_PDL_BUFFER_INDEX));
	uint64_t read_index = alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_C_PDL_BUFFER_INDEX));
	uint64_t read_spc = alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA));

	LM_CHECK(h18_after(pdl_at_pointer, read_index) == 1);
	LM_CHECK(h18_after(pdl_at_index, read_index) == 1);
	LM_CHECK(h18_after(pdl_at_index, read_spc) == 0);
	/* A CALL's push marks the SPC word it wrote. */
	LM_CHECK(h18_after(jump(LM_CADR_XFER_CALL, 0, 20), read_spc) == 1);
}

/* 8.11: the map mark */

LM_TEST(cadr_step_h18_counts_a_map_use_right_after_a_map_write)
{
	uint64_t map_write = alu(LM_CADR_ALU_SETA, F(A_SOURCE, 1) | dest_f(LM_CADR_DEST_VMA_WRITE_MAP));
	uint64_t read = alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_MEMORY_MAP_DATA));
	uint32_t enables[] = {UINT32_C(1) << 25, UINT32_C(1) << 26, 0};

	for (size_t i = 0; i < COUNT(enables); i++) {
		lm_cadr_t *m = machine_at(10);

		m->a_memory[1] = enables[i];
		put(m, 10, map_write);
		put(m, 11, read);
		step_ok(m);
		LM_CHECK(measure.marks.map_marked == (enables[i] != 0));
		step_ok(m);
		LM_CHECK(measure.h18 == (enables[i] != 0 ? 1u : 0u) && !measure.marks.map_marked);
	}

	/* A map dispatch reads the map through MD in its own step: a use. */
	lm_cadr_t *m = machine_at(10);

	m->a_memory[1] = UINT32_C(1) << 25;
	set_dmem(m, 0x20, dmem(LM_CADR_XFER_BRANCH, 0, 70));
	set_dmem(m, 0x21, dmem(LM_CADR_XFER_BRANCH, 0, 71));
	put(m, 10, map_write);
	put(m, 11, dispatch(0x20, F(M_ADDRESS, 1) | F(DISPATCH_LENGTH, 1) | F(DISPATCH_MAP, 1)));
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 1);

	/* A step between clears the mark. */
	m = machine_at(10);

	m->a_memory[1] = UINT32_C(1) << 25;
	put(m, 10, map_write);
	put(m, 12, read);
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 0);
}

/*
 * 8.11: a map write and a started cycle are not uses. Each reaches the map
 * in the cycle after its step, when the previous step's write has landed
 * (the PROM's CLEAR-LEVEL-2-MAP loop; PHYS-MEM-READ).
 */
LM_TEST(cadr_step_h18_does_not_count_a_level_2_write_right_after_a_map_write)
{
	uint64_t level_1 = alu(LM_CADR_ALU_SETA, F(A_SOURCE, 1) | dest_f(LM_CADR_DEST_VMA_WRITE_MAP));
	uint64_t level_2 = alu(LM_CADR_ALU_SETA, F(A_SOURCE, 2) | dest_f(LM_CADR_DEST_VMA_WRITE_MAP));
	lm_cadr_t *m = machine_at(10);

	m->a_memory[1] = UINT32_C(1) << 26;
	m->a_memory[2] = UINT32_C(1) << 25;
	put(m, 10, level_1);
	put(m, 11, level_2);
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 0);
	LM_CHECK(measure.marks.map_marked);

	/* A cycle started next maps its address a cycle later too (PHYS-MEM-READ). */
	m = machine_at(10);
	m->a_memory[2] = UINT32_C(1) << 25;
	put(m, 10, level_2);
	put(m, 11, alu(LM_CADR_ALU_SETZ, dest_f(LM_CADR_DEST_VMA_START_READ)));
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 0);
}

/*
 * Engine 4.5: with counts by address attached, a count goes to the
 * executing word's address in the space it came from: a PDL read at
 * control-store address 11, a map use at PROM address 1.
 */
LM_TEST(cadr_step_h18_counts_by_the_executing_address_and_its_space)
{
	static lm_cadr_address_counts_t by_address;
	static uint64_t prom[LM_CADR_PROM_WORDS];
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH)));
	put(m, 11, alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_C_PDL_BUFFER_POINTER)));
	measure.h18_by_address = &by_address;
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 1 && by_address.control[11] == 1 && by_address.prom[11] == 0);

	prom[0] = alu(LM_CADR_ALU_SETA, F(A_SOURCE, 1) | dest_f(LM_CADR_DEST_VMA_WRITE_MAP));
	prom[1] = alu(LM_CADR_ALU_SETM, msrc(LM_CADR_MSRC_MEMORY_MAP_DATA));
	m = machine_at(0);
	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, COUNT(prom)));
	lm_cadr_fetch_load_mode(fetch_source, 0, false);
	m->a_memory[1] = UINT32_C(1) << 25;
	measure.h18_by_address = &by_address;
	step_ok(m);
	step_ok(m);
	LM_CHECK(measure.h18 == 1 && measure.executed.prom);
	LM_CHECK(by_address.prom[1] == 1 && by_address.control[1] == 0 && by_address.control[11] == 1);
}

/*
 * H13: with step counts by address attached, every completed step counts
 * at its address in the space it came from, an inhibited step included;
 * with none attached nothing is counted.
 */
LM_TEST(cadr_step_counts_each_step_by_its_address_and_space)
{
	static lm_cadr_address_counts_t by_address;
	static uint64_t prom[LM_CADR_PROM_WORDS];
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETZ, 0));
	put(m, 11, alu(LM_CADR_ALU_SETZ, 0));
	m->pending.inhibit = true;
	measure.steps_by_address = &by_address;
	step_ok(m);
	step_ok(m);
	LM_CHECK(by_address.control[10] == 1 && by_address.control[11] == 1 && by_address.prom[10] == 0);

	prom[0] = alu(LM_CADR_ALU_SETZ, 0);
	m = machine_at(0);
	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, COUNT(prom)));
	lm_cadr_fetch_load_mode(fetch_source, 0, false);
	measure.steps_by_address = &by_address;
	step_ok(m);
	LM_CHECK(by_address.prom[0] == 1 && by_address.control[0] == 0);
	measure.steps_by_address = NULL;
	step_ok(m);
	LM_CHECK(by_address.prom[0] == 1 && by_address.prom[1] == 0);
}

/*
 * H14: with the counts attached, a word that writes OA counts at its
 * address and by the half it loads; the word OA then modifies counts at
 * its address; an inhibited step counts nothing and leaves OA for the next
 * word. A write of OA with 0 is a write, and no modification is then in
 * effect. With no counts attached nothing is counted.
 */
LM_TEST(cadr_step_counts_oa_writes_and_the_words_oa_modifies)
{
	static lm_cadr_h14_t h14;
	lm_cadr_t *m = machine_at(10);

	put(m, 10, alu(LM_CADR_ALU_SETA, F(A_SOURCE, 1) | dest_f(LM_CADR_DEST_OA_REG_LOW)));
	put(m, 11, alu(LM_CADR_ALU_SETZ, 0));
	put(m, 12, alu(LM_CADR_ALU_SETZ, 0));
	put(m, 13, alu(LM_CADR_ALU_SETA, F(A_SOURCE, 2) | dest_f(LM_CADR_DEST_OA_REG_HIGH)));
	put(m, 14, alu(LM_CADR_ALU_SETZ, 0));
	/* An A-memory destination whose address bits spell OA-REG-LOW is no OA write. */
	put(m, 15, alu(LM_CADR_ALU_SETA, F(A_SOURCE, 1) | dest_a(0) | dest_f(LM_CADR_DEST_OA_REG_LOW)));
	m->a_memory[1] = UINT32_C(1) << 14; /* the word's M destination becomes location 1 */
	measure.h14 = &h14;
	step_ok(m);
	m->pending.inhibit = true;
	step_ok(m);
	step_ok(m);
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(h14.executed == 5 && h14.oa_writes.control[15] == 0 && m->pending.oa == 0);
	LM_CHECK(h14.oa_writes.control[10] == 1 && h14.oa_writes.control[13] == 1 && h14.oa_low == 1 &&
	         h14.oa_high == 1);
	LM_CHECK(h14.oa_modified.control[11] == 0 && h14.oa_modified.control[12] == 1);
	LM_CHECK(h14.oa_modified.control[10] == 0 && h14.oa_modified.control[13] == 0 &&
	         h14.oa_modified.control[14] == 0);
	LM_CHECK(h14.after_load == 0);

	h14 = (lm_cadr_h14_t){0};
	m = machine_at(10);
	put(m, 10, alu(LM_CADR_ALU_SETA, F(A_SOURCE, 1) | dest_f(LM_CADR_DEST_OA_REG_LOW)));
	put(m, 11, alu(LM_CADR_ALU_SETZ, 0));
	m->a_memory[1] = UINT32_C(1) << 14;
	step_ok(m);
	step_ok(m);
	LM_CHECK(h14.oa_writes.control[10] == 0 && h14.oa_low == 0 && h14.oa_modified.control[11] == 0);
}

/*
 * H14: a control-store write counts at the address it writes, in the
 * writing word's space, and so does a dispatch-memory write; a write by a
 * control-store word, after the PROM's load, is logged with its step from
 * power-on. A full log keeps its entries and counts on.
 */
LM_TEST(cadr_step_counts_control_store_and_dispatch_writes_and_logs_those_after_the_load)
{
	static lm_cadr_h14_t h14;
	static uint64_t prom[LM_CADR_PROM_WORDS];
	lm_cadr_t *m = machine_at(10);

	put(m, 10, jump(LM_CADR_XFER_WRITE_I_MEM, 0, 300));
	put(m, 11, alu(LM_CADR_ALU_SETZ, 0));
	put(m, 12, dispatch(01234, F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM)));
	m->counts.steps = 500;
	measure.h14 = &h14;
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(h14.control_writes.control[300] == 1 && h14.control_writes.prom[300] == 0);
	LM_CHECK(h14.dispatch_writes.control[01234] == 1 && h14.dispatch_writes.prom[01234] == 0);
	LM_CHECK(h14.after_load == 2);
	LM_CHECK(h14.log[0].step == 500 && h14.log[0].memory == LM_CADR_H14_CONTROL_STORE && h14.log[0].address == 300 &&
	         h14.log[0].pc == 10);
	LM_CHECK(h14.log[1].step == 502 && h14.log[1].memory == LM_CADR_H14_DISPATCH_MEMORY &&
	         h14.log[1].address == 01234 && h14.log[1].pc == 12);

	h14 = (lm_cadr_h14_t){0};
	h14.after_load = LM_CADR_H14_LOG_ENTRIES;
	prom[0] = jump(LM_CADR_XFER_WRITE_I_MEM, 0, 301);
	prom[1] = alu(LM_CADR_ALU_SETZ, 0);
	prom[2] = dispatch(7, F(MISC, LM_CADR_MISC_WRITE_DISPATCH_RAM));
	m = machine_at(0);
	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, COUNT(prom)));
	lm_cadr_fetch_load_mode(fetch_source, 0, false);
	measure.h14 = &h14;
	step_ok(m);
	step_ok(m);
	step_ok(m);
	LM_CHECK(h14.control_writes.prom[301] == 1 && h14.dispatch_writes.prom[7] == 1);
	LM_CHECK(h14.after_load == LM_CADR_H14_LOG_ENTRIES);

	m = machine_at(10);
	put(m, 10, jump(LM_CADR_XFER_WRITE_I_MEM, 0, 302));
	m->counts.steps = 77;
	measure.h14 = &h14;
	step_ok(m);
	LM_CHECK(h14.control_writes.control[302] == 1 && h14.after_load == LM_CADR_H14_LOG_ENTRIES + 1u);
	LM_CHECK(h14.log[LM_CADR_H14_LOG_ENTRIES - 1u].step == 0); /* not overwritten by step 77 */
}

/* 6.1, 7.4, 7.5: the remaining DISPATCH and POPJ cases */

LM_TEST(cadr_step_dispatch_misc_3_with_lc_bit_1_set_keeps_the_rotation_usim_default)
{
	lm_cadr_t *m = machine_at(10);

	m->m_memory[1] = 1;
	m->lc = 2;
	set_dmem(m, 0x41, dmem(LM_CADR_XFER_BRANCH, 0, 77));
	put(m, 10, dispatch(0x40, F(M_ADDRESS, 1) | F(DISPATCH_LENGTH, 1) |
	                              F(MISC, LM_CADR_MISC_INSTRUCTION_STREAM)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 77);
}

LM_TEST(cadr_step_dispatch_own_address_has_no_effect_on_branch_or_return_usim_default)
{
	lm_cadr_t *m = machine_at(200);

	set_dmem(m, 0x10, dmem(LM_CADR_XFER_BRANCH, 1, 600));
	put(m, 200, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 600 && m->pending.inhibit && m->spc_pointer == 0);

	m = machine_at(200);
	m->spc_pointer = 1;
	m->spc[1] = 300;
	set_dmem(m, 0x10, dmem(LM_CADR_XFER_RETURN, 1, 600));
	put(m, 200, dispatch(0x10, F(DISPATCH_PUSH_OWN_ADDRESS, 1)));
	step_ok(m);
	LM_CHECK(m->pending.unpc == 300 && m->pending.inhibit && m->spc_pointer == 0);
}

LM_TEST(cadr_step_a_transfer_cancels_popj_usim_default)
{
	static const struct {
		bool dispatch;
		uint32_t transfer;
		uint32_t unpc;
		uint32_t spc_pointer;
	} cases[] = {
	    {true, LM_CADR_XFER_BRANCH, 600, 2},
	    {true, LM_CADR_XFER_CALL, 600, 3},
	    {false, LM_CADR_XFER_CALL, 600, 3},
	    {false, LM_CADR_XFER_RETURN, 222, 1},
	};

	for (size_t i = 0; i < COUNT(cases); i++) {
		lm_cadr_t *m = machine_at(10);

		m->spc_pointer = 2;
		m->spc[1] = 111;
		m->spc[2] = 222;
		set_dmem(m, 0x10, dmem(cases[i].transfer, 0, 600));
		put(m, 10, (cases[i].dispatch ? dispatch(0x10, 0) : jump(cases[i].transfer, 0, 600)) |
		               F(POPJ, 1));
		step_ok(m);
		LM_CHECK(m->pending.unpc == cases[i].unpc && m->spc_pointer == cases[i].spc_pointer);
	}
}

/* The micro record's view of a step (docs/micro-record.md 3). */
LM_TEST(cadr_step_leaves_what_it_executed_for_the_micro_record)
{
	lm_cadr_t *m = machine_at(10);
	uint64_t word = alu(LM_CADR_ALU_SETO, dest_a(5));
	uint64_t oa = F(ALU_UNUSED_9, 1);
	lm_cadr_executed_t before;

	put(m, 10, word);
	m->pending.oa = oa;
	step_ok(m);
	LM_CHECK(m->opc[0] == 10 && measure.executed.word == (word | oa));
	LM_CHECK(!measure.executed.prom && !measure.executed.inhibited);
	LM_CHECK(measure.executed.written && measure.executed.out == UINT32_MAX);
	LM_CHECK(measure.executed.dest == ((dest_a(5) >> LM_CADR_F_DESTINATION_POS) &
	                                   LM_CADR_FIELD_MASK(LM_CADR_F_DESTINATION_SIZE)));

	/* An inhibited step executes no word and writes nothing. */
	put(m, 11, word);
	m->pending.inhibit = true;
	step_ok(m);
	LM_CHECK(m->opc[0] == 11 && measure.executed.inhibited);
	LM_CHECK(measure.executed.word == 0 && !measure.executed.written);

	/* A word that stops leaves the last completed step's view. */
	put(m, 12, word | F(STATISTICS, 1));
	before = measure.executed;
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(memcmp(&measure.executed, &before, sizeof before) == 0);

	/* An access that stops ends a step that completes and is published. */
	m = machine_at(20);
	put(m, 20, alu(LM_CADR_ALU_SETO, dest_f(LM_CADR_DEST_VMA_START_WRITE)));
	stub.result[LM_CADR_REQUEST_WRITE] = LM_CADR_BUS_UNIMPLEMENTED;
	LM_CHECK(step(m) == LM_CADR_UNIMPLEMENTED && stop.cause == LM_CADR_CAUSE_ACCESS);
	LM_CHECK(m->counts.steps == 1 && measure.executed.written &&
	         measure.executed.out == UINT32_MAX);

	/* A halting step is published. */
	m = machine_at(30);
	put(m, 30, jump(LM_CADR_XFER_BRANCH, 0, 40) | F(MISC, LM_CADR_MISC_HALT_CONS));
	LM_CHECK(step(m) == LM_CADR_HALT);
	LM_CHECK(m->opc[0] == 30 && measure.executed.word != 0 && !measure.executed.written);

	/* With PROM-disable clear the word comes from the PROM. */
	m = machine_at(0);
	lm_cadr_fetch_load_mode(fetch_source, 0, false);
	step_ok(m);
	LM_CHECK(measure.executed.prom && m->opc[0] == 0);
}
