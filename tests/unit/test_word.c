/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include <stddef.h>
#include <stdint.h>

#include "lm/word.h"
#include "lm_test.h"

#define ALL_ONES UINT32_C(0xffffffff)

/* Pointer values that exercise every bit of the field and its edges. */
static const uint32_t pointers[] = {
	0, 1, UINT32_C(0x00aaaaaa), UINT32_C(0x01555555), LM_Q_POINTER_MASK,
};

LM_TEST(every_data_type_round_trips_through_make_and_extract)
{
	for (uint32_t dtp = 0; dtp < LM_DATA_TYPE_COUNT; dtp++) {
		for (size_t i = 0; i < sizeof(pointers) / sizeof(pointers[0]); i++) {
			lm_q_t q = lm_q_make(LM_CDR_NEXT, dtp, pointers[i]);

			LM_CHECK(lm_q_data_type(q) == dtp);
			LM_CHECK(lm_q_cdr_code(q) == LM_CDR_NEXT);
			LM_CHECK(lm_q_pointer(q) == pointers[i]);
		}
	}
}

LM_TEST(every_cdr_code_round_trips_through_make_and_extract)
{
	for (uint32_t cdr = 0; cdr < LM_CDR_CODE_COUNT; cdr++) {
		for (uint32_t dtp = 0; dtp < LM_DATA_TYPE_COUNT; dtp++) {
			lm_q_t q = lm_q_make(cdr, dtp, LM_Q_POINTER_MASK);

			LM_CHECK(lm_q_cdr_code(q) == cdr);
			LM_CHECK(lm_q_data_type(q) == dtp);
			LM_CHECK(lm_q_pointer(q) == LM_Q_POINTER_MASK);
		}
	}
}

LM_TEST(table_codes_are_the_system_100_numbers)
{
	LM_CHECK(LM_DATA_TYPE_COUNT == 29);
	LM_CHECK(LM_DTP_TRAP == 0);
	LM_CHECK(LM_DTP_FIX == 5);
	LM_CHECK(LM_DTP_LIST == 14);
	LM_CHECK(LM_DTP_CHARACTER == 28);
	LM_CHECK(LM_CDR_CODE_COUNT == 4);
	LM_CHECK(LM_CDR_NORMAL == 0 && LM_CDR_ERROR == 1);
	LM_CHECK(LM_CDR_NIL == 2 && LM_CDR_NEXT == 3);
	LM_CHECK(LM_Q_CDR_CODE_MASK == UINT32_C(0xc0000000));
	LM_CHECK(LM_Q_DATA_TYPE_MASK == UINT32_C(0x3e000000));
	LM_CHECK(LM_Q_POINTER_MASK == UINT32_C(0x01ffffff));
}

LM_TEST(data_types_beyond_the_table_are_undefined)
{
	for (uint32_t dtp = 0; dtp < LM_DATA_TYPE_COUNT; dtp++)
		LM_CHECK(lm_data_type_is_defined(dtp));
	for (uint32_t dtp = LM_DATA_TYPE_COUNT;
	    dtp <= LM_Q_DATA_TYPE_MASK >> LM_Q_DATA_TYPE_POS; dtp++)
		LM_CHECK(!lm_data_type_is_defined(dtp));
	LM_CHECK(!lm_data_type_is_defined(ALL_ONES));
}

LM_TEST(array_types_beyond_the_table_are_undefined)
{
	LM_CHECK(LM_ARRAY_TYPE_COUNT == 20);
	LM_CHECK(lm_array_type_is_defined(LM_ART_ERROR));
	LM_CHECK(lm_array_type_is_defined(LM_ART_COMPLEX_FPS_FLOAT));
	LM_CHECK(!lm_array_type_is_defined(LM_ARRAY_TYPE_COUNT));
	LM_CHECK(!lm_array_type_is_defined(ALL_ONES));
}

LM_TEST(only_dtp_fix_words_are_fixnums)
{
	for (uint32_t dtp = 0; dtp < LM_DATA_TYPE_COUNT; dtp++)
		LM_CHECK(lm_q_is_fixnum(lm_q_make(0, dtp, 0)) == (dtp == LM_DTP_FIX));
}

LM_TEST(fields_of_a_word_with_all_bits_set_are_all_ones)
{
	LM_CHECK(lm_q_cdr_code(ALL_ONES) == 3);
	LM_CHECK(lm_q_data_type(ALL_ONES) == 31);
	LM_CHECK(lm_q_pointer(ALL_ONES) == LM_Q_POINTER_MASK);
	LM_CHECK(LM_FIELD_GET(ALL_ONES, HEADER_TYPE_FIELD) == 31);
	LM_CHECK(LM_FIELD_GET(ALL_ONES, ARRAY_INDEX_LENGTH_IF_SHORT) ==
	    LM_ARRAY_MAX_SHORT_INDEX_LENGTH);
	LM_CHECK(LM_FIELD_GET(ALL_ONES, ARRAY_LEADER_LENGTH) ==
	    LM_ARRAY_LEADER_LENGTH);
	LM_CHECK(LM_FIELD_GET(ALL_ONES, Q_HIGH_HALF) == 0xffff);
}

LM_TEST(fields_of_a_word_with_no_bits_set_are_zero)
{
	LM_CHECK(lm_q_cdr_code(0) == 0);
	LM_CHECK(lm_q_data_type(0) == 0);
	LM_CHECK(lm_q_pointer(0) == 0);
	LM_CHECK(LM_FIELD_GET(0, HEADER_TYPE_FIELD) == 0);
	LM_CHECK(LM_FIELD_GET(0, Q_HIGH_HALF) == 0);
}

LM_TEST(setters_change_only_their_field)
{
	LM_CHECK(lm_q_with_cdr_code(ALL_ONES, 0) == ~LM_Q_CDR_CODE_MASK);
	LM_CHECK(lm_q_with_data_type(ALL_ONES, 0) == ~LM_Q_DATA_TYPE_MASK);
	LM_CHECK(lm_q_with_pointer(ALL_ONES, 0) == ~LM_Q_POINTER_MASK);
	LM_CHECK(lm_q_with_cdr_code(0, 3) == LM_Q_CDR_CODE_MASK);
	LM_CHECK(lm_q_with_data_type(0, 31) == LM_Q_DATA_TYPE_MASK);
	LM_CHECK(lm_q_with_pointer(0, LM_Q_POINTER_MASK) == LM_Q_POINTER_MASK);
}

LM_TEST(arguments_wider_than_their_field_are_truncated)
{
	LM_CHECK(lm_q_make(ALL_ONES, 0, 0) == LM_Q_CDR_CODE_MASK);
	LM_CHECK(lm_q_make(0, ALL_ONES, 0) == LM_Q_DATA_TYPE_MASK);
	LM_CHECK(lm_q_make(0, 0, ALL_ONES) == LM_Q_POINTER_MASK);
	LM_CHECK(LM_FIELD_PUT(0, HEADER_TYPE_FIELD, ALL_ONES) ==
	    LM_HEADER_TYPE_FIELD_MASK);
}

LM_TEST(fixnum_bounds_are_the_25_bit_range)
{
	LM_CHECK(LM_FIXNUM_BITS == 25);
	LM_CHECK(LM_FIXNUM_MIN == -16777216);
	LM_CHECK(LM_FIXNUM_MAX == 16777215);
}

LM_TEST(fixnum_min_and_max_encode_and_round_trip)
{
	lm_q_t q = 0;

	LM_CHECK(lm_q_from_fixnum(LM_FIXNUM_MAX, &q));
	LM_CHECK(q == lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 0x00ffffff));
	LM_CHECK(lm_q_fixnum_value(q) == LM_FIXNUM_MAX);
	LM_CHECK(lm_q_from_fixnum(LM_FIXNUM_MIN, &q));
	LM_CHECK(q == lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 0x01000000));
	LM_CHECK(lm_q_fixnum_value(q) == LM_FIXNUM_MIN);
	LM_CHECK(lm_q_is_fixnum(q));
}

LM_TEST(fixnums_outside_the_range_are_rejected_and_leave_the_output)
{
	const int64_t outside[] = {
		(int64_t)LM_FIXNUM_MAX + 1, (int64_t)LM_FIXNUM_MIN - 1,
		INT32_MAX, INT32_MIN, INT64_MAX, INT64_MIN,
	};

	for (size_t i = 0; i < sizeof(outside) / sizeof(outside[0]); i++) {
		lm_q_t q = UINT32_C(0x12345678);

		LM_CHECK(!lm_fixnum_in_range(outside[i]));
		LM_CHECK(!lm_q_from_fixnum(outside[i], &q));
		LM_CHECK(q == UINT32_C(0x12345678));
	}
	LM_CHECK(lm_fixnum_in_range(0));
	LM_CHECK(lm_fixnum_in_range(-1));
}

LM_TEST(fixnum_sign_bit_extends)
{
	LM_CHECK(lm_q_fixnum_value(lm_q_make(0, LM_DTP_FIX, 0x01ffffff)) == -1);
	LM_CHECK(lm_q_fixnum_value(lm_q_make(0, LM_DTP_FIX, 0x01000000)) ==
	    LM_FIXNUM_MIN);
	LM_CHECK(lm_q_fixnum_value(lm_q_make(0, LM_DTP_FIX, 0x00ffffff)) ==
	    LM_FIXNUM_MAX);
	/* The CDR code and data type do not leak into the value. */
	LM_CHECK(lm_q_fixnum_value(ALL_ONES) == -1);
	LM_CHECK(lm_q_fixnum_value(~LM_Q_POINTER_MASK) == 0);
}

/*
 * Every pointer value decodes to a distinct fixnum that encodes back to it,
 * so no pattern other than zero reads as zero: there is no negative zero.
 */
LM_TEST(every_fixnum_pattern_round_trips_and_only_zero_is_zero)
{
	uint32_t mismatches = 0;
	uint32_t zeros = 0;

	for (uint32_t p = 0; p <= LM_Q_POINTER_MASK; p++) {
		lm_q_t q = lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, p);
		int32_t n = lm_q_fixnum_value(q);
		lm_q_t back = 0;

		if (n == 0)
			zeros++;
		if (!lm_q_from_fixnum(n, &back) || back != q)
			mismatches++;
	}
	LM_CHECK(mismatches == 0);
	LM_CHECK(zeros == 1);
}

LM_TEST(array_element_tables_are_indexed_by_array_type)
{
	LM_CHECK(lm_array_elements_per_q[LM_ART_1B] == 32);
	LM_CHECK(lm_array_elements_per_q[LM_ART_FLOAT] == -2);
	LM_CHECK(lm_array_elements_per_q[LM_ART_ERROR] == 0);
	LM_CHECK(lm_array_bits_per_element[LM_ART_STRING] == 8);
	LM_CHECK(lm_array_bits_per_element[LM_ART_Q] == 0);
	LM_CHECK(lm_array_bits_per_element[LM_ART_ERROR] == 0);
}

/* Every code the array-type field holds indexes the tables in bounds. */
LM_TEST(array_element_tables_cover_every_array_type_field_value)
{
	const uint32_t last = LM_FIELD_GET(ALL_ONES, ARRAY_TYPE_FIELD);

	LM_CHECK(sizeof(lm_array_elements_per_q) == last + 1);
	LM_CHECK(sizeof(lm_array_bits_per_element) == last + 1);
	LM_CHECK(lm_array_elements_per_q[last] == 0);
	LM_CHECK(lm_array_bits_per_element[LM_ARRAY_TYPE_COUNT] == 0);
}
