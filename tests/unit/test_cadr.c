/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The CADR machine structure, decoder, ALU, byte extractor, fetch source
 * and functional sources and destinations (lm/cadr.h). A test whose name
 * ends in usim_default checks a behaviour cadr.json takes from its
 * `default` where the documents and usim disagree or the documents are
 * silent; the ones ending in provisional check a choice cadr.json leaves
 * open (named in the test).
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm_test.h"

#include "cadr_alu_vectors.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const uint32_t operands[] = {
	0, 1, UINT32_C(0x7fffffff), UINT32_C(0x80000000), UINT32_C(0xffffffff),
	UINT32_C(0x12345678), UINT32_C(0xa5a5a5a5),
};

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;

/* The storage is made a fetch source once and powered on for each test. */
static lm_cadr_t *
fresh_machine(void)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_init(&machine, fetch_source);
	return &machine;
}

static lm_cadr_alu_out_t
cond(uint32_t function, uint32_t c, uint32_t m, uint32_t a, uint32_t q)
{
	return lm_cadr_alu_conditional(function, c, m, a, q);
}

static uint32_t
alu_word(const lm_cadr_fields_t *f, uint32_t m, uint32_t a, uint32_t *q)
{
	return lm_cadr_alu_word(f, m, a, q);
}

static const uint32_t prom_disable = UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS;

static uint64_t
field_bits(uint32_t value, int pos)
{
	return (uint64_t)value << pos;
}

/* Decode */

LM_TEST(cadr_decode_reads_each_field_at_its_generated_position)
{
	uint64_t word = field_bits(LM_CADR_CLASS_JUMP, LM_CADR_F_OPCODE_POS) |
	                field_bits(1, LM_CADR_F_POPJ_POS) |
	                field_bits(0x2aa, LM_CADR_F_A_SOURCE_POS) |
	                field_bits(0x25, LM_CADR_F_M_SOURCE_POS) |
	                field_bits(0x1abc, LM_CADR_F_JUMP_NEW_PC_POS) |
	                field_bits(3, LM_CADR_F_MISC_POS) |
	                field_bits(LM_CADR_XFER_CALL, LM_CADR_F_JUMP_TRANSFER_POS) |
	                field_bits(1, LM_CADR_F_JUMP_N_POS) |
	                field_bits(0x15, LM_CADR_F_JUMP_TEST_POS);
	lm_cadr_fields_t f = lm_cadr_decode(word);

	LM_CHECK(f.opcode == LM_CADR_CLASS_JUMP);
	LM_CHECK(f.popj == 1);
	LM_CHECK(f.a_source == 0x2aa && f.dispatch_constant == 0x2aa);
	LM_CHECK(f.m_source == 0x25 && f.m_functional == 1 && f.m_address == 5);
	LM_CHECK(f.jump_new_pc == 0x1abc);
	LM_CHECK(f.misc == 3);
	LM_CHECK(f.jump_transfer == LM_CADR_XFER_CALL && f.jump_r == 0 && f.jump_p == 1);
	LM_CHECK(f.jump_n == 1 && f.jump_invert == 0 && f.jump_test == 0x15);
	LM_CHECK(f.statistics == 0 && f.unused_47 == 0);
}

LM_TEST(cadr_decode_of_all_ones_fills_every_field_to_its_width)
{
	lm_cadr_fields_t f = lm_cadr_decode(LM_CADR_WORD48_MASK);

	LM_CHECK(f.destination == 0xfff && f.dest_a_address == 0x3ff);
	LM_CHECK(f.dest_functional == 0x1f && f.dest_m_address == 0x1f);
	LM_CHECK(f.dispatch_address == 0x7ff && f.jump_new_pc == 0x3fff);
	LM_CHECK(f.alu_function == 0x1f && f.q_control == 3 && f.byte_length_minus_1 == 0x1f);
	LM_CHECK(f.unused_47 == 1 && f.statistics == 1 && f.ilong == 1);
}

LM_TEST(cadr_decode_ignores_bits_above_47)
{
	lm_cadr_fields_t f = lm_cadr_decode(~LM_CADR_WORD48_MASK);

	LM_CHECK(f.unused_47 == 0 && f.opcode == 0 && f.a_source == 0);
}

/* ALU */

LM_TEST(cadr_alu_every_function_and_carry_matches_cadr_json_formulas_usim_default)
{
	for (size_t i = 0; i < COUNT(cadr_alu_vectors); i++) {
		const struct cadr_alu_vector *v = &cadr_alu_vectors[i];
		lm_cadr_alu_out_t out = lm_cadr_alu(v->function, v->carry, v->m, v->a);

		LM_CHECK(out.value == v->value);
		LM_CHECK(out.sign == v->sign);
	}
}

LM_TEST(cadr_alu_assembler_names_compute_their_operations)
{
	for (size_t i = 0; i < COUNT(operands); i++) {
		for (size_t j = 0; j < COUNT(operands); j++) {
			uint32_t m = operands[i], a = operands[j];

			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_ADD, 0, m, a).value == m + a);
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_ADD, 1, m, a).value == m + a + 1u);
			/* SUB is M-A-1 with carry-in 1. */
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_M_A_1, 1, m, a).value == m - a);
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_UNNAMED_28, 1, m, a).value == m + 1u);
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_M_PLUS_M, 1, m, a).value == m + m + 1u);
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_SETM, 1, m, a).value == m);
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_SETA, 0, m, a).value == a);
			LM_CHECK(lm_cadr_alu(LM_CADR_ALU_XOR, 0, m, a).value == (m ^ a));
		}
	}
}

LM_TEST(cadr_alu_true_sign_is_the_sign_of_the_exact_sum_usim_default)
{
	/* 0x7fffffff + 1 overflows to a negative word; the sum is positive. */
	lm_cadr_alu_out_t out = lm_cadr_alu(LM_CADR_ALU_ADD, 1, UINT32_C(0x7fffffff), 0);

	LM_CHECK(out.value == UINT32_C(0x80000000) && out.sign == 0);
	out = lm_cadr_alu(LM_CADR_ALU_ADD, 0, UINT32_C(0x80000000), UINT32_C(0x80000000));
	LM_CHECK(out.value == 0 && out.sign == 1);
	/* A logical result's sign is its bit 31. */
	out = lm_cadr_alu(LM_CADR_ALU_SETO, 0, 0, 0);
	LM_CHECK(out.value == UINT32_C(0xffffffff) && out.sign == 1);
	LM_CHECK(lm_cadr_output_bus(LM_CADR_OBUS_OUTPUT_SELECTOR_RIGHTSHIFT_1,
	                            lm_cadr_alu(LM_CADR_ALU_ADD, 1, UINT32_C(0x7fffffff), 0), 0, 0,
	                            0) == UINT32_C(0x40000000));
}

LM_TEST(cadr_output_bus_byte_extractor_rotates_m_unmasked_usim_default)
{
	lm_cadr_alu_out_t alu = {UINT32_C(0xdeadbeef), 1};

	LM_CHECK(lm_cadr_output_bus(LM_CADR_OBUS_BYTE_EXTRACTOR, alu, UINT32_C(0x80000001), 4, 0) ==
	         UINT32_C(0x00000018));
	LM_CHECK(lm_cadr_output_bus(LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL, alu, 0, 4, 0) == alu.value);
}

LM_TEST(cadr_output_bus_left_shift_takes_q_bit_31_before_the_q_operation_usim_default)
{
	lm_cadr_fields_t f = lm_cadr_decode(0);
	uint32_t q = UINT32_C(0x80000000);

	f.alu_function = LM_CADR_ALU_SETM;
	f.output_bus = LM_CADR_OBUS_OUTPUT_SELECTOR_LEFTSHIFT_1;
	f.q_control = LM_CADR_QCTL_SHIFT_Q_LEFT;
	/* Q shifts in the complement of ALU bit 31, which is 1 here. */
	LM_CHECK(alu_word(&f, UINT32_C(0x40000002), 0, &q) == UINT32_C(0x80000005));
	LM_CHECK(q == UINT32_C(0x00000001));
}

LM_TEST(cadr_q_control_shifts_loads_or_keeps_q)
{
	uint32_t q = UINT32_C(0x40000001);

	LM_CHECK(lm_cadr_q_next(LM_CADR_QCTL_NONE, q, 0) == q);
	LM_CHECK(lm_cadr_q_next(LM_CADR_QCTL_SHIFT_Q_LEFT, q, UINT32_C(0x80000000)) ==
	         UINT32_C(0x80000002));
	LM_CHECK(lm_cadr_q_next(LM_CADR_QCTL_SHIFT_Q_LEFT, q, 0) == UINT32_C(0x80000003));
	LM_CHECK(lm_cadr_q_next(LM_CADR_QCTL_SHIFT_Q_RIGHT, q, 1) == UINT32_C(0xa0000000));
	LM_CHECK(lm_cadr_q_next(LM_CADR_QCTL_SHIFT_Q_RIGHT, q, 2) == UINT32_C(0x20000000));
	LM_CHECK(lm_cadr_q_next(LM_CADR_QCTL_LOAD_Q, q, 1234) == 1234);
}

/* Thirty-two multiply steps as the assembler pairs them. */
static void
multiply(uint32_t multiplicand, uint32_t multiplier, uint32_t *high, uint32_t *low)
{
	lm_cadr_fields_t f = lm_cadr_decode(0);
	uint32_t acc = 0, q = multiplier;

	f.alu_conditional = 1;
	f.alu_function = LM_CADR_CALU_MULTIPLY_STEP;
	f.output_bus = LM_CADR_OBUS_OUTPUT_SELECTOR_RIGHTSHIFT_1;
	f.q_control = LM_CADR_QCTL_SHIFT_Q_RIGHT;
	for (int i = 0; i < 32; i++)
		acc = alu_word(&f, acc, multiplicand, &q);
	*high = acc;
	*low = q;
}

LM_TEST(cadr_multiply_steps_form_the_signed_product_usim_default)
{
	static const int32_t multiplicands[] = {0, 1, 12345, -5, 0x7fffffff, INT32_MIN};
	static const int32_t multipliers[] = {0, 1, 6789, 7, 0x7fffffff};

	for (size_t i = 0; i < COUNT(multiplicands); i++) {
		for (size_t j = 0; j < COUNT(multipliers); j++) {
			int64_t product = (int64_t)multiplicands[i] * multipliers[j];
			uint32_t high, low;

			multiply((uint32_t)multiplicands[i], (uint32_t)multipliers[j], &high, &low);
			LM_CHECK(low == (uint32_t)(uint64_t)product);
			LM_CHECK(high == (uint32_t)((uint64_t)product >> 32));
		}
	}
}

LM_TEST(cadr_multiply_step_adds_a_only_when_q_bit_0_is_set_usim_default)
{
	LM_CHECK(cond(LM_CADR_CALU_MULTIPLY_STEP, 1, 5, 3, 1).value == 8);
	LM_CHECK(cond(LM_CADR_CALU_MULTIPLY_STEP, 1, 5, 3, 0).value == 5);
	/* Bits 7-5 do not change the multiply step. */
	LM_CHECK(cond(0x1c, 0, 5, 3, 1).value == 8);
}

LM_TEST(cadr_divide_step_adds_or_subtracts_by_q_bit_0_and_the_sign_of_a_usim_default)
{
	uint32_t minus_3 = UINT32_C(0xfffffffd);

	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP, 0, 10, 3, 1).value == 7);
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP, 0, 10, 3, 0).value == 13);
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP, 0, 10, minus_3, 1).value == 7);
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP, 0, 10, minus_3, 0).value == 13);
	/* The carry-in and bit 7 have no effect. */
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP, 1, 10, 3, 1).value == 7);
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP | 0x10, 0, 10, 3, 1).value == 7);
	/* The true sign is the exact difference's. */
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_STEP, 0, UINT32_C(0x80000000), 1, 1)
	             .sign == 1);
}

LM_TEST(cadr_divide_first_step_takes_q_bit_0_as_1_usim_default)
{
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_FIRST_STEP, 0, 10, 3, 0).value == 7);
	LM_CHECK(cond(LM_CADR_CALU_DIVIDE_FIRST_STEP, 0, 10, UINT32_C(0xfffffffd),
	                                 0).value == 7);
}

LM_TEST(cadr_divide_remainder_correction_keeps_m_or_adds_magnitude_usim_default)
{
	uint32_t code = LM_CADR_CALU_DIVIDE_REMAINDER_CORRECTION_STEP;

	LM_CHECK(cond(code, 0, 10, 3, 1).value == 10);
	LM_CHECK(cond(code, 0, 10, 3, 0).value == 13);
	LM_CHECK(cond(code, 0, 10, UINT32_C(0xfffffffd), 0).value == 13);
}

LM_TEST(cadr_divide_with_bits_6_and_5_passes_m_through_usim_default)
{
	/* Codes 13 and 29: R = M and S its bit 31, whatever Q bit 0 and A are. */
	static const uint32_t codes[] = {LM_CADR_CALU_DIVIDE_BITS_6_AND_5, 29};

	for (size_t i = 0; i < COUNT(codes); i++)
		for (uint32_t q = 0; q < 2; q++)
			for (size_t a = 0; a < COUNT(operands); a++) {
				lm_cadr_alu_out_t out = cond(codes[i], 1, UINT32_C(0x80000010),
				                             operands[a], q);

				LM_CHECK(out.value == UINT32_C(0x80000010) && out.sign == 1);
			}
}

LM_TEST(cadr_conditional_codes_17_21_25_are_codes_1_5_9_usim_default)
{
	static const uint32_t pairs[][2] = {{17, 1}, {21, 5}, {25, 9}};

	for (size_t i = 0; i < COUNT(pairs); i++)
		for (uint32_t q = 0; q < 2; q++)
			for (size_t m = 0; m < COUNT(operands); m++)
				for (size_t a = 0; a < COUNT(operands); a++) {
					lm_cadr_alu_out_t x = cond(pairs[i][0], 1, operands[m], operands[a], q);
					lm_cadr_alu_out_t y = cond(pairs[i][1], 0, operands[m], operands[a], q);

					LM_CHECK(x.value == y.value && x.sign == y.sign);
				}
}

LM_TEST(cadr_conditional_codes_2_and_3_are_the_ordinary_functions_usim_default)
{
	for (uint32_t code = 0; code < 32; code++) {
		if ((code & 3u) < 2)
			continue;
		for (size_t i = 0; i < COUNT(operands); i++) {
			lm_cadr_alu_out_t plain = lm_cadr_alu(code, 1, operands[i], 7);
			lm_cadr_alu_out_t conditional = cond(code, 1, operands[i], 7, 0);

			LM_CHECK(plain.value == conditional.value && plain.sign == conditional.sign);
		}
	}
}

/* Byte extractor */

LM_TEST(cadr_byte_mask_is_the_length_at_the_rotation_or_empty_past_bit_31)
{
	for (uint32_t mr = 0; mr < 2; mr++) {
		for (uint32_t r = 0; r < 32; r++) {
			for (uint32_t lm1 = 0; lm1 < 32; lm1++) {
				uint32_t at = mr ? r : 0, want = 0;

				for (uint32_t bit = at; bit <= at + lm1 && at + lm1 < 32; bit++)
					want |= UINT32_C(1) << bit;
				LM_CHECK(lm_cadr_byte_mask(mr, r, lm1) == want);
			}
		}
	}
}

LM_TEST(cadr_byte_modes_merge_the_masked_source_into_a)
{
	static const uint32_t ms[] = {UINT32_C(0x12345678), UINT32_C(0xffffffff)};
	uint32_t a = UINT32_C(0xa5a5a5a5);

	for (size_t i = 0; i < COUNT(ms); i++) {
		for (uint32_t r = 0; r < 32; r++) {
			for (uint32_t lm1 = 0; lm1 < 32; lm1++) {
				uint32_t m = ms[i], rotated = lm_cadr_rotate(m, r);
				uint32_t low = lm_cadr_byte_mask(0, r, lm1), at = lm_cadr_byte_mask(1, r, lm1);

				LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_LDB, r, lm1, m, a) ==
				         ((rotated & low) | (a & ~low)));
				LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_SELECTIVE_DEPOSIT, r, lm1, m, a) ==
				         ((m & at) | (a & ~at)));
				LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_DPB, r, lm1, m, a) ==
				         ((rotated & at) | (a & ~at)));
			}
		}
	}
}

LM_TEST(cadr_byte_ldb_and_dpb_move_a_nibble)
{
	/* LDB of bits 7-4: rotate left 28 (right 4), length 4. */
	LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_LDB, 28, 3, UINT32_C(0x12345678), 0) == 7);
	/* DPB of 0xf at bits 11-8 into A. */
	LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_DPB, 8, 3, 0xf, UINT32_C(0x11111111)) ==
	         UINT32_C(0x11111f11));
	/* A mask past bit 31 is empty: the result is A. */
	LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_DPB, 30, 3, 0xf, 42) == 42);
}

LM_TEST(cadr_byte_mode_0_outputs_zero_usim_default)
{
	LM_CHECK(lm_cadr_byte(LM_CADR_BYTE_MODE_UNNAMED_0, 0, 31, UINT32_C(0xffffffff),
	                      UINT32_C(0xffffffff)) == 0);
}

/* Fetch source */

LM_TEST(cadr_fetch_init_rejects_small_or_misaligned_storage)
{
	LM_CHECK(lm_cadr_fetch_size() <= sizeof(fetch_storage));
	LM_CHECK(lm_cadr_fetch_init(fetch_storage, lm_cadr_fetch_size() - 1) == NULL);
	LM_CHECK(lm_cadr_fetch_init((char *)fetch_storage + 1, sizeof(fetch_storage) - 8) == NULL);
	LM_CHECK(lm_cadr_fetch_init(NULL, sizeof(fetch_storage)) == NULL);
}

LM_TEST(cadr_fetch_reads_the_prom_until_prom_disable_usim_default)
{
	lm_cadr_t *m = fresh_machine();
	uint64_t prom[2] = {UINT64_C(0x123456789abc), UINT64_C(0xffff000000000001)};

	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, 2));
	lm_cadr_fetch_store(m->fetch, 0, 77);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == prom[0]);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 1) == 1);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 2) == 0);
	/* Every address above 511 reads 0 while the PROM is enabled. */
	lm_cadr_fetch_store(m->fetch, 600, 5);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 600) == 0);
	lm_cadr_fetch_load_mode(m->fetch, prom_disable, false);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == 77);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 600) == 5);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 600 + LM_CADR_CONTROL_STORE_WORDS) == 5);
	LM_CHECK(!lm_cadr_fetch_load_prom(m->fetch, prom, LM_CADR_PROM_WORDS + 1));
}

LM_TEST(cadr_fetch_reset_enables_the_prom_from_the_fetch_after_next_usim_default)
{
	lm_cadr_t *m = fresh_machine();
	uint64_t prom[1] = {UINT64_C(0x123)};
	uint64_t g;

	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, 1));
	lm_cadr_fetch_store(m->fetch, 0, 77);
	lm_cadr_fetch_load_mode(m->fetch, prom_disable, false);
	g = lm_cadr_fetch_generation(m->fetch);
	lm_cadr_fetch_reset(m->fetch);
	/* 12.2: the next fetch is unchanged, so is the generation. */
	LM_CHECK(lm_cadr_fetch_mode(m->fetch) == 0 && lm_cadr_fetch_prom_disable_due(m->fetch));
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == 77 && lm_cadr_fetch_generation(m->fetch) == g);
	lm_cadr_fetch_end_step(m->fetch, 0);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == prom[0]);
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g + 1);

	/* Reset keeps whatever source the next fetch would have used. */
	lm_cadr_fetch_load_mode(m->fetch, 0, true);
	lm_cadr_fetch_reset(m->fetch);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == 77);
	lm_cadr_fetch_load_mode(m->fetch, prom_disable, true);
	lm_cadr_fetch_reset(m->fetch);
	LM_CHECK(!lm_cadr_fetch_prom_disable_due(m->fetch));
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == prom[0]);
}

LM_TEST(cadr_fetch_generation_grows_with_each_change_of_what_is_fetched)
{
	lm_cadr_t *m = fresh_machine();
	lm_cadr_fetch_t *f = m->fetch;
	uint64_t g = lm_cadr_fetch_generation(f);
	uint32_t disable = UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS;

	LM_CHECK(g > 0);
	lm_cadr_fetch_store(f, 1, 2);
	LM_CHECK(lm_cadr_fetch_generation(f) == ++g);
	LM_CHECK(lm_cadr_fetch_load_prom(f, NULL, 0));
	LM_CHECK(lm_cadr_fetch_generation(f) == ++g);
	/* A mode write changes nothing fetched until the change completes. */
	lm_cadr_fetch_write_mode(f, disable);
	LM_CHECK(lm_cadr_fetch_generation(f) == g);
	LM_CHECK(!lm_cadr_fetch_prom_disable_due(f));
	lm_cadr_fetch_end_step(f, 0);
	LM_CHECK(lm_cadr_fetch_generation(f) == g && lm_cadr_fetch_prom_disable_due(f));
	lm_cadr_fetch_end_step(f, disable);
	LM_CHECK(lm_cadr_fetch_generation(f) == ++g && !lm_cadr_fetch_prom_disable_due(f));
	/* A mode write that leaves PROM-disable alone makes no change due. */
	lm_cadr_fetch_write_mode(f, disable | 3u);
	lm_cadr_fetch_end_step(f, disable);
	LM_CHECK(lm_cadr_fetch_generation(f) == g && !lm_cadr_fetch_prom_disable_due(f));
	LM_CHECK(lm_cadr_fetch_mode(f) == (disable | 3u));
	lm_cadr_fetch_load_mode(f, 0, true);
	LM_CHECK(lm_cadr_fetch_generation(f) == ++g);
	lm_cadr_fetch_reset(f);
	LM_CHECK(lm_cadr_fetch_generation(f) == g);
	lm_cadr_fetch_power_on(f);
	LM_CHECK(lm_cadr_fetch_generation(f) == ++g);
}

LM_TEST(cadr_fetch_store_keeps_48_bits_at_a_14_bit_address)
{
	lm_cadr_t *m = fresh_machine();

	lm_cadr_fetch_load_mode(m->fetch, prom_disable, false);
	lm_cadr_fetch_store(m->fetch, LM_CADR_CONTROL_STORE_WORDS + 9, ~UINT64_C(0));
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 9) == LM_CADR_WORD48_MASK);
}


/* Functional sources and destinations */

static uint32_t
read_source(lm_cadr_t *m, uint32_t code)
{
	uint32_t value = UINT32_C(0xdeadbeef);

	LM_CHECK(lm_cadr_read_functional(m, code, &value) == LM_CADR_OK);
	return value;
}

static lm_cadr_request_t
write_dest(lm_cadr_t *m, uint32_t code, uint32_t value)
{
	lm_cadr_request_t request = LM_CADR_REQUEST_BUS_RESET;

	LM_CHECK(lm_cadr_write_functional(m, code, value, &request) == LM_CADR_OK);
	return request;
}

LM_TEST(cadr_pdl_push_pop_and_index_wrap_modulo_1024)
{
	lm_cadr_t *m = fresh_machine();

	write_dest(m, LM_CADR_DEST_PDL_BUFFER_POINTER, UINT32_C(0xfffffbff));
	LM_CHECK(read_source(m, LM_CADR_MSRC_PDL_BUFFER_POINTER) == 0x3ff);
	write_dest(m, LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH, 11);
	LM_CHECK(m->pdl_pointer == 0 && m->pdl[0] == 11);
	write_dest(m, LM_CADR_DEST_C_PDL_BUFFER_POINTER, 12);
	LM_CHECK(read_source(m, LM_CADR_MSRC_C_PDL_BUFFER_POINTER) == 12);
	LM_CHECK(read_source(m, LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP) == 12);
	LM_CHECK(m->pdl_pointer == 0x3ff);
	write_dest(m, LM_CADR_DEST_PDL_BUFFER_INDEX, 0x405);
	write_dest(m, LM_CADR_DEST_C_PDL_BUFFER_INDEX, 99);
	LM_CHECK(m->pdl[5] == 99);
	LM_CHECK(read_source(m, LM_CADR_MSRC_PDL_BUFFER_INDEX) == 5);
	LM_CHECK(read_source(m, LM_CADR_MSRC_C_PDL_BUFFER_INDEX) == 99);
}

LM_TEST(cadr_spc_push_and_pop_through_the_functional_codes)
{
	lm_cadr_t *m = fresh_machine();

	m->spc_pointer = 31;
	write_dest(m, LM_CADR_DEST_MICRO_STACK_DATA_PUSH, UINT32_C(0xfff80123));
	LM_CHECK(m->spc_pointer == 0 && m->spc[0] == 0x123);
	write_dest(m, LM_CADR_DEST_MICRO_STACK_DATA_PUSH, UINT32_C(0x7ffff));
	LM_CHECK(read_source(m, LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA) ==
	         ((UINT32_C(1) << 24) | UINT32_C(0x7ffff)));
	LM_CHECK(read_source(m, LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP) ==
	         ((UINT32_C(1) << 24) | UINT32_C(0x7ffff)));
	LM_CHECK(read_source(m, LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP) == 0x123);
	LM_CHECK(m->spc_pointer == 31);
}

LM_TEST(cadr_lc_and_interrupt_control_read_back_through_source_11)
{
	lm_cadr_t *m = fresh_machine();

	LM_CHECK(write_dest(m, LM_CADR_DEST_INTERRUPT_CONTROL, UINT32_C(0xcc000000)) ==
	         LM_CADR_REQUEST_NONE);
	LM_CHECK(m->interrupt_control == UINT32_C(0x0c000000));
	write_dest(m, LM_CADR_DEST_LOCATION_COUNTER, UINT32_C(0xffffffff));
	/* Halfword mode clears LC bit 0; need-fetch reads in bit 31. */
	LM_CHECK(m->lc == UINT32_C(0x3fffffe) && m->need_fetch);
	LM_CHECK(read_source(m, LM_CADR_MSRC_LOCATION_COUNTER) == UINT32_C(0x8ffffffe));
	write_dest(m, LM_CADR_DEST_INTERRUPT_CONTROL, UINT32_C(1) << LM_CADR_IC_BYTE_MODE_POS);
	write_dest(m, LM_CADR_DEST_LOCATION_COUNTER, 7);
	LM_CHECK(read_source(m, LM_CADR_MSRC_LOCATION_COUNTER) == UINT32_C(0xa0000007));
}

LM_TEST(cadr_interrupt_control_bit_28_requests_a_bus_reset_usim_default)
{
	lm_cadr_t *m = fresh_machine();

	LM_CHECK(write_dest(m, LM_CADR_DEST_INTERRUPT_CONTROL,
	                    UINT32_C(1) << LM_CADR_IC_BUS_RESET_POS) == LM_CADR_REQUEST_BUS_RESET);
}

LM_TEST(cadr_vma_and_md_destinations_load_and_request_their_cycles)
{
	static const struct {
		uint32_t code;
		lm_cadr_request_t request;
		bool md;
	} cases[] = {
		{LM_CADR_DEST_VMA, LM_CADR_REQUEST_NONE, false},
		{LM_CADR_DEST_VMA_START_READ, LM_CADR_REQUEST_READ, false},
		{LM_CADR_DEST_VMA_START_WRITE, LM_CADR_REQUEST_WRITE, false},
		{LM_CADR_DEST_VMA_WRITE_MAP, LM_CADR_REQUEST_MAP_WRITE, false},
		{LM_CADR_DEST_MD, LM_CADR_REQUEST_NONE, true},
		{LM_CADR_DEST_MD_START_READ, LM_CADR_REQUEST_READ, true},
		{LM_CADR_DEST_MD_START_WRITE, LM_CADR_REQUEST_WRITE, true},
		{LM_CADR_DEST_MD_WRITE_MAP, LM_CADR_REQUEST_MAP_WRITE, true},
	};

	for (size_t i = 0; i < COUNT(cases); i++) {
		lm_cadr_t *m = fresh_machine();
		uint32_t value = UINT32_C(0x1000) + (uint32_t)i;

		LM_CHECK(write_dest(m, cases[i].code, value) == cases[i].request);
		LM_CHECK((cases[i].md ? m->md : m->vma) == value);
		LM_CHECK((cases[i].md ? m->vma : m->md) == 0);
		LM_CHECK(read_source(m, cases[i].md ? LM_CADR_MSRC_READ_MEMORY_DATA : LM_CADR_MSRC_VMA) ==
		         value);
	}
}

LM_TEST(cadr_oa_destinations_each_load_their_half_of_oa)
{
	lm_cadr_t *m = fresh_machine();

	write_dest(m, LM_CADR_DEST_OA_REG_LOW, UINT32_C(0xffffffff));
	LM_CHECK(m->pending.oa == UINT64_C(0x3ffffff));
	write_dest(m, LM_CADR_DEST_OA_REG_HIGH, UINT32_C(0xffffffff));
	LM_CHECK(m->pending.oa == LM_CADR_WORD48_MASK);
	write_dest(m, LM_CADR_DEST_OA_REG_HIGH, 2);
	LM_CHECK(m->pending.oa == ((UINT64_C(2) << 26) | UINT64_C(0x3ffffff)));
	write_dest(m, LM_CADR_DEST_OA_REG_LOW, 1);
	LM_CHECK(m->pending.oa == ((UINT64_C(2) << 26) | 1u));
}

LM_TEST(cadr_register_sources_read_their_registers)
{
	lm_cadr_t *m = fresh_machine();

	m->dispatch_constant = 0x3ff;
	m->q = 0x51;
	LM_CHECK(read_source(m, LM_CADR_MSRC_READ_I_ARG) == 0x3ff);
	LM_CHECK(read_source(m, LM_CADR_MSRC_Q_R) == 0x51);
}

LM_TEST(cadr_opc_source_reads_opc_slot_0_usim_default)
{
	lm_cadr_t *m = fresh_machine();

	m->opc[0] = 0x2345;
	m->opc[1] = 0x1111;
	LM_CHECK(read_source(m, LM_CADR_MSRC_C_OPC_BUFFER) == 0x2345);
}

LM_TEST(cadr_reserved_sources_13_and_22_read_zero_usim_default)
{
	lm_cadr_t *m = fresh_machine();

	LM_CHECK(read_source(m, LM_CADR_MSRC_RESERVED_13) == 0);
	LM_CHECK(read_source(m, LM_CADR_MSRC_RESERVED_22) == 0);
}

LM_TEST(cadr_undefined_sources_and_destinations_and_source_4_are_unimplemented_usim_default)
{
	static const uint32_t sources[] = {LM_CADR_MSRC_ILLEGAL_4, LM_CADR_MSRC_MEMORY_MAP_DATA,
	                                   14, 15, 16, 19, 23, 31, 32};
	static const uint32_t dests[] = {3, 4, 7, 20, 23, 28, 31, 32};
	lm_cadr_t *m = fresh_machine();

	m->pdl_pointer = 7;
	for (size_t i = 0; i < COUNT(sources); i++) {
		uint32_t value = 5;

		LM_CHECK(lm_cadr_read_functional(m, sources[i], &value) == LM_CADR_UNIMPLEMENTED);
		LM_CHECK(value == 5 && m->pdl_pointer == 7);
	}
	for (size_t i = 0; i < COUNT(dests); i++) {
		lm_cadr_request_t request = LM_CADR_REQUEST_READ;

		LM_CHECK(lm_cadr_write_functional(m, dests[i], 1, &request) == LM_CADR_UNIMPLEMENTED);
		LM_CHECK(request == LM_CADR_REQUEST_NONE);
	}
}

LM_TEST(cadr_init_clears_the_machine_and_attaches_the_fetch_source)
{
	lm_cadr_t *m = fresh_machine();

	m->a_memory[1023] = 1;
	m->pending.inhibit = true;
	lm_cadr_init(m, m->fetch);
	LM_CHECK(m->a_memory[1023] == 0 && !m->pending.inhibit && m->fetch != NULL);
	LM_CHECK(lm_cadr_a(m, 1024 + 3) == &m->a_memory[3]);
	LM_CHECK(lm_cadr_m(m, 32 + 3) == &m->m_memory[3]);
	LM_CHECK(lm_cadr_map_2(m, 1024) == &m->map_2[0]);
	LM_CHECK(lm_cadr_map_1(m, 2048 + 1) == &m->map_1[1]);
	LM_CHECK(lm_cadr_dmem(m, 2048 + 5) == &m->dmem[5]);
}

LM_TEST(cadr_prom_ends_at_word_511_usim_default)
{
	static uint64_t prom[LM_CADR_PROM_WORDS];
	lm_cadr_t *m = fresh_machine();

	prom[LM_CADR_PROM_WORDS - 1] = 0x511;
	LM_CHECK(lm_cadr_fetch_load_prom(m->fetch, prom, LM_CADR_PROM_WORDS));
	lm_cadr_fetch_store(m->fetch, LM_CADR_PROM_WORDS, 0x512);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, LM_CADR_PROM_WORDS - 1) == 0x511);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, LM_CADR_PROM_WORDS) == 0);
}

LM_TEST(cadr_a_refused_prom_load_changes_nothing)
{
	static uint64_t prom[LM_CADR_PROM_WORDS + 1];
	lm_cadr_t *m = fresh_machine();
	uint64_t g = lm_cadr_fetch_generation(m->fetch);

	prom[0] = 9;
	LM_CHECK(!lm_cadr_fetch_load_prom(m->fetch, prom, LM_CADR_PROM_WORDS + 1));
	LM_CHECK(!lm_cadr_fetch_load_prom(m->fetch, NULL, 1));
	LM_CHECK(lm_cadr_fetch_generation(m->fetch) == g);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, 0) == 0);
}

LM_TEST(cadr_interrupt_control_write_with_bit_28_clear_resets_nothing_usim_default)
{
	lm_cadr_t *m = fresh_machine();

	write_dest(m, LM_CADR_DEST_INTERRUPT_CONTROL, UINT32_C(1) << LM_CADR_IC_BUS_RESET_POS);
	/* The memo's reset on the 1-to-0 change is the discrepancy. */
	LM_CHECK(write_dest(m, LM_CADR_DEST_INTERRUPT_CONTROL, 0) == LM_CADR_REQUEST_NONE);
}
