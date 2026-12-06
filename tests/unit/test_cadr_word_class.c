/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_cadr_word_class (machine contract 2.3, 4.1): the classification the
 * step checks each word with and the T0 census reports. The step's own
 * tests (test_cadr_step.c) run the stop forms; these check the answer
 * without a step.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm_test.h"

#define F(field, value) ((uint64_t)(value) << LM_CADR_F_##field##_POS)
#define FORM_BIT(name) (UINT32_C(1) << LM_CADR_FORM_##name)

static uint64_t
msrc(uint32_t code)
{
	return F(M_FUNCTIONAL, 1) | F(M_ADDRESS, code);
}

LM_TEST(cadr_word_class_of_the_all_zero_word_is_plain)
{
	lm_cadr_word_class_t c = lm_cadr_word_class(0);

	LM_CHECK(c.stop == LM_CADR_CAUSE_NONE);
	LM_CHECK(!c.reserved_source);
	/* OUTPUT_BUS_0 is the form of an ALU word with output bus 0 other than all zero. */
	LM_CHECK(c.forms == 0);
}

/*
 * 2.3, 4.2: with bit 25 set, bit 24 of the destination has no effect; the
 * word keeps the census form.
 */
LM_TEST(cadr_word_class_a_memory_destination_with_bit_24_has_no_stop)
{
	lm_cadr_word_class_t c = lm_cadr_word_class(F(DEST_A_SELECT, 1) | F(DEST_UNUSED_24, 1) |
	                                            F(DEST_A_ADDRESS, 01777));

	LM_CHECK(c.stop == LM_CADR_CAUSE_NONE && (c.forms & FORM_BIT(DEST_UNUSED_24)));
}

LM_TEST(cadr_word_class_names_the_stop_form_and_the_form_bit)
{
	struct {
		uint64_t word;
		lm_cadr_cause_t stop;
		uint32_t form;
	} cases[] = {
	    {F(STATISTICS, 1), LM_CADR_CAUSE_S1_STATISTICS, FORM_BIT(STATISTICS)},
	    {msrc(LM_CADR_MSRC_ILLEGAL_4), LM_CADR_CAUSE_S2_M_SOURCE, FORM_BIT(M_SOURCE)},
	    {msrc(31), LM_CADR_CAUSE_S2_M_SOURCE, FORM_BIT(M_SOURCE)},
	    {F(DEST_FUNCTIONAL, 3), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL, FORM_BIT(DEST_FUNCTIONAL)},
	    {F(DEST_FUNCTIONAL, 31), LM_CADR_CAUSE_S4_DEST_FUNCTIONAL, FORM_BIT(DEST_FUNCTIONAL)},
	    {F(DEST_UNUSED_24, 1), LM_CADR_CAUSE_S3_DEST_UNUSED_24, FORM_BIT(DEST_UNUSED_24)},
	    {F(DEST_UNUSED_24, 1) | F(DEST_FUNCTIONAL, 3), LM_CADR_CAUSE_S3_DEST_UNUSED_24,
	     FORM_BIT(DEST_UNUSED_24)},
	    {msrc(LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP) |
	         F(DEST_FUNCTIONAL, LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH),
	     LM_CADR_CAUSE_S5_POP_AND_PUSH, FORM_BIT(POP_AND_PUSH)},
	    {F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_TEST_KIND, 1) | F(JUMP_TEST, 8),
	     LM_CADR_CAUSE_S6_JUMP_TEST, FORM_BIT(JUMP_TEST)},
	    {F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_TRANSFER, LM_CADR_XFER_WRITE_I_MEM) | F(POPJ, 1),
	     LM_CADR_CAUSE_S7_POPJ, FORM_BIT(POPJ)},
	};

	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		lm_cadr_word_class_t c = lm_cadr_word_class(cases[i].word);

		LM_CHECK(c.stop == cases[i].stop);
		LM_CHECK((c.forms & cases[i].form) != 0);
	}
}

LM_TEST(cadr_word_class_reads_reserved_sources_as_no_stop)
{
	for (uint32_t code = 0; code < 32; code++) {
		lm_cadr_word_class_t c = lm_cadr_word_class(msrc(code));

		LM_CHECK(c.reserved_source == (code == 13 || code == 22));
		if (code == 13 || code == 22)
			LM_CHECK(c.stop == LM_CADR_CAUSE_NONE);
	}
	/* An M memory read of address 13 is not a functional read. */
	LM_CHECK(!lm_cadr_word_class(F(M_ADDRESS, 13)).reserved_source);
}
