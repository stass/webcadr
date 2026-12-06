/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The table of inline forms (docs/design-ucode-compiler.md 5.4): the one
 * place where the emitter says again what T0's C says. Each form names
 * the field values it covers, the Wasm it emits and the T0 function it
 * stands for; a part of a step no form covers is an operation call.
 * Whatever depends on the word alone, a field or a byte mask, is computed
 * here by T0's own function (rule 2).
 *
 * The forms, the sources for every class and the rest for ALU and BYTE
 * words (a JUMP's condition and transfer, and a DISPATCH, are operations):
 *
 *   sources      M memory, or the M source Q, VMA or MD; and A memory:
 *                the scratchpad and plain-register reads of read_sources
 *                and lm_cadr_read_functional
 *   compute      an ALU function that is not conditional, with its carry,
 *                output bus and Q control: lm_cadr_alu_word; a BYTE word
 *                with MR or SR set and the word's own rotation:
 *                lm_cadr_byte, its mask from lm_cadr_byte_mask
 *   destination  an A-memory write, or the M-memory write and its A copy
 *                behind the functional destination that writes nothing:
 *                write_destination
 */

#include "emit.h"

/*
 * One ALU function (cadr.dl alu_functions), as T0's table states it: a
 * term is a truth table over one bit of M and one of A, bit (2m + a)
 * being its value for that pair. A logical function is terms[0]; an
 * arithmetic one is the exact sum of its terms, each sign-extended and
 * negated where negates says, plus constant and the carry-in.
 *
 * The rows restate src/cadr/alu_table.h rather than include it: src/aot
 * holds no generated file and reads nothing outside it but T0's
 * functions (6.2, 6.5), so an edit to a row changes the code ABI
 * version. aot_alu_forms_agree_with_lm_cadr_alu in tests/unit/test_aot.c
 * holds each row to lm_cadr_alu().
 */
static const lm_aot_alu_form_t alu_forms[32] = {
	[LM_CADR_ALU_SETZ] = { false, { 0x0, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_AND] = { false, { 0x8, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_ANDCA] = { false, { 0x4, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_SETM] = { false, { 0xc, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_ANDCM] = { false, { 0x2, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_SETA] = { false, { 0xa, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_XOR] = { false, { 0x6, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_IOR] = { false, { 0xe, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_ANDCB] = { false, { 0x1, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_EQV] = { false, { 0x9, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_SETCA] = { false, { 0x5, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_ORCA] = { false, { 0xd, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_SETCM] = { false, { 0x3, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_ORCM] = { false, { 0xb, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_ORCB] = { false, { 0x7, 0x0 }, { false, false }, 0 },
	[LM_CADR_ALU_SETO] = { false, { 0xf, 0x0 }, { false, false }, 0 },
	[16] = { true, { 0x0, 0x0 }, { false, false }, -1 },
	[17] = { true, { 0x8, 0x0 }, { false, false }, -1 },
	[18] = { true, { 0x4, 0x0 }, { false, false }, -1 },
	[19] = { true, { 0xc, 0x0 }, { false, false }, -1 },
	[20] = { true, { 0xd, 0x0 }, { false, false }, 0 },
	[21] = { true, { 0xd, 0x8 }, { false, false }, 0 },
	[22] = { true, { 0xc, 0xa }, { false, true }, -1 },  /* M-A-1 */
	[23] = { true, { 0xd, 0xc }, { false, false }, 0 },
	[24] = { true, { 0xe, 0x0 }, { false, false }, 0 },
	[25] = { true, { 0xc, 0xa }, { false, false }, 0 },  /* ADD */
	[26] = { true, { 0xe, 0x4 }, { false, false }, 0 },
	[27] = { true, { 0xe, 0xc }, { false, false }, 0 },
	[28] = { true, { 0xc, 0x0 }, { false, false }, 0 },
	[29] = { true, { 0xc, 0x8 }, { false, false }, 0 },
	[30] = { true, { 0xc, 0x4 }, { false, false }, 0 },
	[31] = { true, { 0xc, 0xc }, { false, false }, 0 },  /* M+M */
};

_Static_assert(sizeof alu_forms / sizeof alu_forms[0] == 1u << LM_CADR_F_ALU_FUNCTION_SIZE,
               "a form for every alu_function code");

const lm_aot_alu_form_t *
lm_aot_alu_form(uint32_t function)
{
	return &alu_forms[function & LM_CADR_FIELD_MASK(LM_CADR_F_ALU_FUNCTION_SIZE)];
}

/* ISO C admits no compound literal as a static initializer. */
static const field_t a_memory = MACHINE_MEMORY_INIT(A_MEMORY, LM_CADR_A_MEMORY_WORDS);
static const field_t m_memory = MACHINE_MEMORY_INIT(M_MEMORY, LM_CADR_M_MEMORY_WORDS);

/* Sources (read_sources) */

/* An M source that is a plain register: its field, or false. */
static bool
find_plain_register(uint32_t code, field_t *field)
{
	switch (code) {
	case LM_CADR_MSRC_Q_R:
		*field = MACHINE_FIELD(Q);
		return true;
	case LM_CADR_MSRC_VMA:
		*field = MACHINE_FIELD(VMA);
		return true;
	case LM_CADR_MSRC_READ_MEMORY_DATA:
		*field = MACHINE_FIELD(MD);
		return true;
	default:
		return false;
	}
}

bool
put_form_sources(writer_t *w, const lm_cadr_fields_t *f)
{
	field_t m_field = m_memory;
	uint32_t m_index = f->m_address;

	if (f->m_functional) {
		if (!find_plain_register(f->m_address, &m_field))
			return false;
		m_index = 0;
	}
	put_load(w, m_field, m_index);
	put_local(w, OP_LOCAL_SET, LOCAL_M);
	put_load(w, a_memory, f->a_source);
	put_local(w, OP_LOCAL_SET, LOCAL_A);
	return true;
}

/* The ALU (lm_cadr_alu_word) */

/* term(): the OR of the minterms table selects, bit k being M = k >> 1, A = k & 1. */
static void
put_term(writer_t *w, uint32_t table)
{
	bool first = true;

	for (uint32_t k = 0; k < 4; k++) {
		if (!(table & (1u << k)))
			continue;
		put_local(w, OP_LOCAL_GET, LOCAL_M);
		if (!(k & 2u)) {
			put_i32_const(w, UINT32_MAX);
			put(w, OP_I32_XOR);
		}
		put_local(w, OP_LOCAL_GET, LOCAL_A);
		if (!(k & 1u)) {
			put_i32_const(w, UINT32_MAX);
			put(w, OP_I32_XOR);
		}
		put(w, OP_I32_AND);
		if (!first)
			put(w, OP_I32_OR);
		first = false;
	}
	if (first)
		put_i32_const(w, 0);
}

/*
 * lm_cadr_alu: LOCAL_VALUE gets the output; an arithmetic function also
 * leaves its exact sum in LOCAL_EXACT, whose bit 32 is the sign.
 */
static void
put_alu_function(writer_t *w, const lm_aot_alu_form_t *form, uint32_t carry)
{
	if (!form->arithmetic) {
		put_term(w, form->terms[0]);
		put_local(w, OP_LOCAL_SET, LOCAL_VALUE);
		return;
	}
	put_i64_const(w, (uint64_t)((int64_t)form->constant + (int64_t)(carry & 1u)));
	for (size_t i = 0; i < 2; i++) {
		if (form->terms[i] == 0)
			continue; /* adds 0 */
		put_term(w, form->terms[i]);
		put(w, OP_I64_EXTEND_I32_S);
		put(w, form->negates[i] ? OP_I64_SUB : OP_I64_ADD);
	}
	put_local(w, OP_LOCAL_TEE, LOCAL_EXACT);
	put(w, OP_I32_WRAP_I64);
	put_local(w, OP_LOCAL_SET, LOCAL_VALUE);
}

/* lm_cadr_output_bus, into LOCAL_RESULT, with Q as it was before the step. */
static void
put_output_bus(writer_t *w, const lm_cadr_fields_t *f, const lm_aot_alu_form_t *form)
{
	switch (f->output_bus & LM_CADR_FIELD_MASK(LM_CADR_F_OUTPUT_BUS_SIZE)) {
	case LM_CADR_OBUS_BYTE_EXTRACTOR:
		/* M rotated by the word's rotation, unmasked. */
		put_local(w, OP_LOCAL_GET, LOCAL_M);
		put_i32_const(w, f->rotation & 31u);
		put(w, OP_I32_ROTL);
		break;
	case LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL:
		put_local(w, OP_LOCAL_GET, LOCAL_VALUE);
		break;
	case LM_CADR_OBUS_OUTPUT_SELECTOR_RIGHTSHIFT_1:
		/* The output over its sign: bits 32-1 of the exact sum, or the output shifted arithmetically. */
		if (form->arithmetic) {
			put_local(w, OP_LOCAL_GET, LOCAL_EXACT);
			put_i64_const(w, 1);
			put(w, OP_I64_SHR_U);
			put(w, OP_I32_WRAP_I64);
		} else {
			put_local(w, OP_LOCAL_GET, LOCAL_VALUE);
			put_i32_const(w, 1);
			put(w, OP_I32_SHR_S);
		}
		break;
	default: /* LM_CADR_OBUS_OUTPUT_SELECTOR_LEFTSHIFT_1: Q bit 31 shifted in */
		put_local(w, OP_LOCAL_GET, LOCAL_VALUE);
		put_i32_const(w, 1);
		put(w, OP_I32_SHL);
		put_load(w, MACHINE_FIELD(Q), 0);
		put_i32_const(w, 31);
		put(w, OP_I32_SHR_U);
		put(w, OP_I32_OR);
		break;
	}
	put_local(w, OP_LOCAL_SET, LOCAL_RESULT);
}

/* lm_cadr_q_next, stored to Q after the output bus has read it. */
static void
put_q_control(writer_t *w, uint32_t control)
{
	const field_t q = MACHINE_FIELD(Q);

	switch (control & LM_CADR_FIELD_MASK(LM_CADR_F_Q_CONTROL_SIZE)) {
	case LM_CADR_QCTL_NONE:
		return;
	case LM_CADR_QCTL_SHIFT_Q_LEFT:
		/* Q over the complement of the output's bit 31. */
		put_base(w, q);
		put_load(w, q, 0);
		put_i32_const(w, 1);
		put(w, OP_I32_SHL);
		put_local(w, OP_LOCAL_GET, LOCAL_VALUE);
		put_i32_const(w, UINT32_MAX);
		put(w, OP_I32_XOR);
		put_i32_const(w, 31);
		put(w, OP_I32_SHR_U);
		put(w, OP_I32_OR);
		break;
	case LM_CADR_QCTL_SHIFT_Q_RIGHT:
		/* The output's bit 0 over Q. */
		put_base(w, q);
		put_load(w, q, 0);
		put_i32_const(w, 1);
		put(w, OP_I32_SHR_U);
		put_local(w, OP_LOCAL_GET, LOCAL_VALUE);
		put_i32_const(w, 31);
		put(w, OP_I32_SHL);
		put(w, OP_I32_OR);
		break;
	default: /* LM_CADR_QCTL_LOAD_Q */
		put_base(w, q);
		put_local(w, OP_LOCAL_GET, LOCAL_VALUE);
		break;
	}
	put_store(w, q, 0);
}

/*
 * Every ALU word without the conditional bit. A conditional word, the
 * multiply and divide steps and the ordinary functions it also selects
 * (lm_cadr_alu_conditional), is the ALU operation's.
 */
static bool
put_alu(writer_t *w, const lm_cadr_fields_t *f)
{
	const lm_aot_alu_form_t *form = lm_aot_alu_form(f->alu_function ^ (LM_T1_SEED(FORM_ALU_NEIGHBOUR) ? 1u : 0u));

	if (f->alu_conditional)
		return false;
	put_alu_function(w, form, f->carry_in);
	put_output_bus(w, f, form);
	put_q_control(w, f->q_control);
	return true;
}

/* The byte extractor (lm_cadr_byte) */

#define BYTE_MR (UINT32_C(1) << (LM_CADR_F_BYTE_MR_POS - LM_CADR_F_BYTE_MODE_POS))
#define BYTE_SR (UINT32_C(1) << (LM_CADR_F_BYTE_SR_POS - LM_CADR_F_BYTE_MODE_POS))

_Static_assert(LM_CADR_F_BYTE_MODE_SIZE == 2 && (BYTE_MR | BYTE_SR) == 3u, "byte_mode is MR and SR");

/*
 * A mode with MR or SR set, rotated by the word's own rotation: misc 3
 * takes the rotation from LC at run time (rotation_count), and mode 0's
 * output of 0 is left to the operation.
 */
static bool
put_byte(writer_t *w, const lm_cadr_fields_t *f)
{
	uint32_t mode = f->byte_mode & LM_CADR_FIELD_MASK(LM_CADR_F_BYTE_MODE_SIZE);
	uint32_t mask;

	if (mode == LM_CADR_BYTE_MODE_UNNAMED_0 || f->misc == LM_CADR_MISC_INSTRUCTION_STREAM)
		return false;
	mask = lm_cadr_byte_mask((mode & BYTE_MR) ? 1u : 0u, f->rotation,
	                         f->byte_length_minus_1 + (LM_T1_SEED(FORM_MASK_OFF_BY_ONE) ? 1u : 0u));
	put_local(w, OP_LOCAL_GET, LOCAL_M);
	if (mode & BYTE_SR) {
		put_i32_const(w, f->rotation & 31u);
		put(w, OP_I32_ROTL);
	}
	put_i32_const(w, mask);
	put(w, OP_I32_AND);
	put_local(w, OP_LOCAL_GET, LOCAL_A);
	put_i32_const(w, ~mask);
	put(w, OP_I32_AND);
	put(w, OP_I32_OR);
	put_local(w, OP_LOCAL_SET, LOCAL_RESULT);
	if (LM_T1_SEED(FORM_LEAVES_A_VALUE))
		put_i32_const(w, 0);
	return true;
}

bool
put_form_compute(writer_t *w, const lm_cadr_fields_t *f)
{
	return f->opcode == LM_CADR_CLASS_ALU ? put_alu(w, f) : put_byte(w, f);
}

/* The destination (write_destination) */

bool
put_form_destination(writer_t *w, const lm_cadr_fields_t *f)
{
	if (f->dest_a_select) {
		put_base(w, a_memory);
		put_local(w, OP_LOCAL_GET, LOCAL_RESULT);
		put_store(w, a_memory, f->dest_a_address);
		return true;
	}
	if (f->dest_functional != LM_CADR_DEST_NONE)
		return false;
	put_base(w, m_memory);
	put_local(w, OP_LOCAL_GET, LOCAL_RESULT);
	put_store(w, m_memory, f->dest_m_address);
	put_base(w, a_memory);
	put_local(w, OP_LOCAL_GET, LOCAL_RESULT);
	put_store(w, a_memory, f->dest_m_address);
	return true;
}
