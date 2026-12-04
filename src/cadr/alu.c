/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The ALU and the byte extractor (cadr.json alu_functions,
 * conditional_alu, output_bus, q_control, byte_modes, byte_mask). Every
 * function here is pure.
 */

#include "lm/cadr.h"

/*
 * One ALU function (tools/lib/lm/gen/cadr_tables.rb AluRow). A term is a
 * truth table over one bit of M and one of A: bit (2m + a) is the term's
 * value for that pair. A logical function is terms[0]; an arithmetic one
 * is the exact sum of its terms, each sign-extended and negated where
 * negates says, plus constant and the carry-in.
 */
typedef struct lm_cadr_alu_row {
	uint8_t arithmetic;
	uint8_t terms[2];
	uint8_t negates[2];
	int8_t constant;
} lm_cadr_alu_row_t;

#include "alu_table.h"

#define FUNCTION_MASK LM_CADR_FIELD_MASK(LM_CADR_F_ALU_FUNCTION_SIZE)
#define SIGN_BIT UINT32_C(0x80000000)

_Static_assert(sizeof(lm_cadr_alu_rows) / sizeof(lm_cadr_alu_rows[0]) == FUNCTION_MASK + 1u,
               "a row for every alu_function code");

static uint32_t
term(uint32_t table, uint32_t m, uint32_t a)
{
	uint32_t bits = 0;

	if (table & 1u)
		bits |= ~m & ~a;
	if (table & 2u)
		bits |= ~m & a;
	if (table & 4u)
		bits |= m & ~a;
	if (table & 8u)
		bits |= m & a;
	return bits;
}

static int64_t
sign_extend(uint32_t value)
{
	return (int64_t)value - ((value & SIGN_BIT) ? INT64_C(0x100000000) : 0);
}

/* The low 32 bits and bit 32 of an exact sum. */
static lm_cadr_alu_out_t
from_exact(int64_t exact)
{
	uint64_t bits = (uint64_t)exact;

	return (lm_cadr_alu_out_t){(uint32_t)bits, (uint32_t)(bits >> 32) & 1u};
}

static lm_cadr_alu_out_t
logical(uint32_t value)
{
	return (lm_cadr_alu_out_t){value, value >> 31};
}

lm_cadr_alu_out_t
lm_cadr_alu(uint32_t function, uint32_t c, uint32_t m, uint32_t a)
{
	const lm_cadr_alu_row_t *row = &lm_cadr_alu_rows[function & FUNCTION_MASK];

	if (!row->arithmetic)
		return logical(term(row->terms[0], m, a));

	int64_t exact = row->constant + (int64_t)(c & 1u);

	for (size_t i = 0; i < 2; i++) {
		int64_t value = sign_extend(term(row->terms[i], m, a));

		exact += row->negates[i] ? -value : value;
	}
	return from_exact(exact);
}

/*
 * cadr.json conditional_alu (default, usim): instruction bits 4-3, the
 * function's bits 1-0, choose the multiply step (0), the divide step (1)
 * or the ordinary function (2, 3). For the divide step, bit 5 (the
 * function's bit 2) selects the remainder correction and bit 6 (bit 3) the
 * first step, which takes Q bit 0 as 1. The steps ignore the carry-in and
 * bit 7; add with carry-in 0 and subtract as the exact difference.
 *
 * cadr.json names no step with bits 5 and 6 both set (codes 13 and 29),
 * and the two modifiers can combine in more than one way, so that form is
 * unimplemented.
 */
#define CALU_STEP_MASK 3u
#define CALU_MULTIPLY 0u
#define CALU_DIVIDE 1u
#define CALU_CORRECTION (LM_CADR_CALU_DIVIDE_REMAINDER_CORRECTION_STEP & ~CALU_STEP_MASK)
#define CALU_FIRST (LM_CADR_CALU_DIVIDE_FIRST_STEP & ~CALU_STEP_MASK)

_Static_assert(LM_CADR_CALU_MULTIPLY_STEP == CALU_MULTIPLY, "multiply step is code 0");
_Static_assert(LM_CADR_CALU_DIVIDE_STEP == CALU_DIVIDE, "divide step is code 1");
_Static_assert(CALU_CORRECTION == 4u && CALU_FIRST == 8u,
               "correction and first step are instruction bits 5 and 6");

lm_cadr_status_t
lm_cadr_alu_conditional(uint32_t function, uint32_t c, uint32_t m, uint32_t a, uint32_t q,
                        lm_cadr_alu_out_t *out)
{
	int64_t sm = sign_extend(m), sa = sign_extend(a);
	bool q0 = (q & 1u) != 0;

	switch (function & CALU_STEP_MASK) {
	case CALU_MULTIPLY:
		*out = from_exact(q0 ? sm + sa : sm);
		return LM_CADR_OK;
	case CALU_DIVIDE: {
		if ((function & CALU_FIRST) && (function & CALU_CORRECTION))
			return LM_CADR_UNIMPLEMENTED;

		bool subtract = q0 || (function & CALU_FIRST);

		if (subtract && (function & CALU_CORRECTION)) {
			*out = from_exact(sm);
			return LM_CADR_OK;
		}
		/* A negative A exchanges add and subtract. */
		if (a & SIGN_BIT)
			subtract = !subtract;
		*out = from_exact(subtract ? sm - sa : sm + sa);
		return LM_CADR_OK;
	}
	default:
		*out = lm_cadr_alu(function, c, m, a);
		return LM_CADR_OK;
	}
}

uint32_t
lm_cadr_rotate(uint32_t m, uint32_t count)
{
	uint32_t n = count & 31u;

	return n == 0 ? m : (m << n) | (m >> (32u - n));
}

uint32_t
lm_cadr_output_bus(uint32_t selector, lm_cadr_alu_out_t alu, uint32_t m, uint32_t rotation,
                   uint32_t q)
{
	switch (selector & LM_CADR_FIELD_MASK(LM_CADR_F_OUTPUT_BUS_SIZE)) {
	case LM_CADR_OBUS_BYTE_EXTRACTOR:
		/* usim: M rotated, unmasked (cadr.json output_bus 0, default). */
		return lm_cadr_rotate(m, rotation);
	case LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL:
		return alu.value;
	case LM_CADR_OBUS_OUTPUT_SELECTOR_RIGHTSHIFT_1:
		return (alu.value >> 1) | ((alu.sign & 1u) << 31);
	default: /* LM_CADR_OBUS_OUTPUT_SELECTOR_LEFTSHIFT_1 */
		return (alu.value << 1) | (q >> 31);
	}
}

uint32_t
lm_cadr_q_next(uint32_t control, uint32_t q, uint32_t alu_value)
{
	switch (control & LM_CADR_FIELD_MASK(LM_CADR_F_Q_CONTROL_SIZE)) {
	case LM_CADR_QCTL_NONE:
		return q;
	case LM_CADR_QCTL_SHIFT_Q_LEFT:
		return (q << 1) | (~alu_value >> 31);
	case LM_CADR_QCTL_SHIFT_Q_RIGHT:
		return (q >> 1) | (alu_value << 31);
	default: /* LM_CADR_QCTL_LOAD_Q */
		return alu_value;
	}
}

lm_cadr_status_t
lm_cadr_alu_word(const lm_cadr_fields_t *f, uint32_t m, uint32_t a, uint32_t *q, uint32_t *bus)
{
	lm_cadr_alu_out_t alu;

	if (!f->alu_conditional)
		alu = lm_cadr_alu(f->alu_function, f->carry_in, m, a);
	else if (lm_cadr_alu_conditional(f->alu_function, f->carry_in, m, a, *q, &alu) != LM_CADR_OK)
		return LM_CADR_UNIMPLEMENTED;
	*bus = lm_cadr_output_bus(f->output_bus, alu, m, f->rotation, *q);
	*q = lm_cadr_q_next(f->q_control, *q, alu.value);
	return LM_CADR_OK;
}

/*
 * cadr.json byte_mask: r is the rotation if MR is set, else 0; l is
 * (r + length_minus_1) mod 32; the mask is bits 31..r AND bits l..0, which
 * is empty when l wraps below r.
 */
uint32_t
lm_cadr_byte_mask(uint32_t mr, uint32_t rotation, uint32_t length_minus_1)
{
	uint32_t r = (mr & 1u) ? rotation & 31u : 0;
	uint32_t l = (r + (length_minus_1 & 31u)) & 31u;

	return (UINT32_C(0xffffffff) << r) & (UINT32_C(0xffffffff) >> (31u - l));
}

#define BYTE_MR (UINT32_C(1) << (LM_CADR_F_BYTE_MR_POS - LM_CADR_F_BYTE_MODE_POS))
#define BYTE_SR (UINT32_C(1) << (LM_CADR_F_BYTE_SR_POS - LM_CADR_F_BYTE_MODE_POS))

_Static_assert(LM_CADR_F_BYTE_MODE_SIZE == 2 && BYTE_MR == 2u && BYTE_SR == 1u,
               "byte_mode is MR over SR");

uint32_t
lm_cadr_byte(uint32_t mode, uint32_t rotation, uint32_t length_minus_1, uint32_t m, uint32_t a)
{
	uint32_t code = mode & LM_CADR_FIELD_MASK(LM_CADR_F_BYTE_MODE_SIZE);

	/* usim outputs 0 for MR and SR both clear (cadr.json byte_modes 0, default). */
	if (code == LM_CADR_BYTE_MODE_UNNAMED_0)
		return 0;

	uint32_t source = (code & BYTE_SR) ? lm_cadr_rotate(m, rotation) : m;
	uint32_t mask = lm_cadr_byte_mask((code & BYTE_MR) ? 1u : 0u, rotation, length_minus_1);

	return (source & mask) | (a & ~mask);
}
