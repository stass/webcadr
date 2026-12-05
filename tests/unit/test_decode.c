/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include <stdint.h>
#include <string.h>

#include "lm/decode.h"
#include "lm_test.h"

/*
 * Instruction words built from the fields of profiles/100/strata/isa.dl: the
 * five-bit wide opcode at bit 9 (its top bit is bit 13, the low bit of the
 * sub-opcode), the destination at bit 14, the sub-opcode at bit 13, the
 * nine-bit displacement at bit 0, whose top three bits are the register.
 */
static uint16_t wide(unsigned op, unsigned dest, unsigned disp)
{
	return (uint16_t)((dest << 14) | (op << 9) | disp);
}

static uint16_t subop(unsigned narrow, unsigned sub, unsigned disp)
{
	return (uint16_t)((sub << 13) | (narrow << 9) | disp);
}

static unsigned addr(unsigned reg, unsigned offset)
{
	return (reg << 6) | offset;
}

static uint16_t misc(unsigned number, unsigned dest)
{
	return number < 512 ? wide(13, dest, number) : wide(29, dest, number - 512);
}

/* The second halfword of an extended address (strata/isa.dl isa_extended_address). */
static uint16_t ext_addr(unsigned reg, unsigned offset)
{
	return (uint16_t)((reg << 6) | (offset & 63) | ((offset >> 6) << 9));
}

static int same(const char *a, const char *b)
{
	return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/*
 * Every encoding decodes, into one form and one status, and the counts
 * match numbers derived here from the table semantics rather than from
 * the decoder. The second halfword is 0 (an extended address then names
 * FEF word 0, a legal operand). Per wide opcode (32) there are 2048 words:
 * 512 displacements times 4 destination values.
 *
 *   forms: ZERO is word 0; MAIN the wide opcodes 0-8 less word 0; ND1-ND3,
 *   BRANCH, MISC and ND4 two wide opcodes each (the narrow opcode and it
 *   plus 16); AREFI opcode 16; NONE the ten opcodes the microcode traps
 *   (15, 17-24, 31).
 *
 *   INVALID: the ten trapping opcodes, and branch sub-opcode 7 (ILLOP),
 *   which is wide opcode 28 with destination bits 3: 512 words.
 *
 *   UNDEFINED: word 0; the one-word register 7 offsets the address modes
 *   leave undefined, 56-62, less 62 where the displacement 510 makes the
 *   address extended (narrow opcode below 12): 6 offsets for MAIN (9
 *   opcodes x 4 destinations) and ND1-ND3 (6 opcodes x 4), all 7 for the
 *   two ND4 sub-opcodes with an address (5 and 6); ND4 sub-opcode 7, 512
 *   words; misc numbers with no operation, x 4 destinations. Misc numbers
 *   0-127 are array references, 128-159 UNBIND and PDL-POP, and misc.json
 *   names 397 distinct numbers from 160 up (counted with
 *   ruby -rjson -e 'e = JSON.parse(File.read("profiles/100/misc.json"))
 *     ["instructions"]["entries"]; p e.map { _1["number"] }.uniq.count { _1 >= 160 }'),
 *   so 1024 - 128 - 32 - 397 = 467 numbers are undefined.
 *
 *   unverified: branch displacement 256, where the microcode's sign bound
 *   (256) and the disassembler's (257) differ, for the 7 valid sub-
 *   opcodes; misc 361 and 510, the conflicting entries, x 4 destinations;
 *   the SELF-MAP offsets 32-55 (24) of one-word register 7 addresses in
 *   MAIN (9 x 4), ND1-ND3 (6 x 4) and the two ND4 address sub-opcodes.
 *
 *   two halfwords: narrow opcode 12 with displacement 511 (2 wide opcodes
 *   x 4), and narrow opcodes 0-11 with displacement 510 (24 x 4).
 */
LM_TEST(decode_classifies_all_encodings)
{
	unsigned forms[LM_FORM_NONE + 1] = {0}, status[3] = {0};
	unsigned unverified = 0, two = 0, bad = 0, w;
	const unsigned per_op = 2048, undefined_misc = 1024 - 128 - 32 - 397;

	for (w = 0; w <= 0xffff; w++) {
		lm_op_t op = lm_decode((uint16_t)w, 0);
		if (op.form > LM_FORM_NONE || op.status > LM_OP_INVALID ||
		    op.len < 1 || op.len > 2 || op.mode >= LM_AMODE_COUNT ||
		    (op.status == LM_OP_LEGAL && op.name == NULL)) {
			bad++;
			continue;
		}
		forms[op.form]++;
		status[op.status]++;
		unverified += op.unverified;
		two += op.len == 2;
	}
	LM_CHECK(bad == 0);
	LM_CHECK(forms[LM_FORM_ZERO] == 1);
	LM_CHECK(forms[LM_FORM_MAIN] == 9 * per_op - 1);
	LM_CHECK(forms[LM_FORM_ND1] == 2 * per_op);
	LM_CHECK(forms[LM_FORM_ND2] == 2 * per_op);
	LM_CHECK(forms[LM_FORM_ND3] == 2 * per_op);
	LM_CHECK(forms[LM_FORM_BRANCH] == 2 * per_op);
	LM_CHECK(forms[LM_FORM_MISC] == 2 * per_op);
	LM_CHECK(forms[LM_FORM_ND4] == 2 * per_op);
	LM_CHECK(forms[LM_FORM_AREFI] == per_op);
	LM_CHECK(forms[LM_FORM_NONE] == 10 * per_op);
	LM_CHECK(status[LM_OP_INVALID] == 10 * per_op + 512);
	LM_CHECK(status[LM_OP_UNDEFINED] ==
	    1 + 6 * 9 * 4 + 6 * 6 * 4 + 7 * 2 + 512 + undefined_misc * 4);
	LM_CHECK(status[LM_OP_LEGAL] ==
	    65536 - status[LM_OP_INVALID] - status[LM_OP_UNDEFINED]);
	LM_CHECK(unverified == 7 + 2 * 4 + 24 * (9 * 4 + 6 * 4 + 2));
	LM_CHECK(two == 2 * 4 + 24 * 4);
}

/*
 * The extended address over every second halfword: register 7 offsets
 * from 56 are undefined and 32-55 are SELF-MAP; bits 13-15 are unused, so
 * each register and offset appears 8 times.
 */
LM_TEST(decode_classifies_all_extended_addresses)
{
	uint16_t move = wide(2, 1, 510);
	unsigned undefined = 0, unverified = 0, fef = 0, e;

	for (e = 0; e <= 0xffff; e++) {
		lm_op_t op = lm_decode(move, (uint16_t)e);
		undefined += op.status == LM_OP_UNDEFINED;
		unverified += op.unverified;
		fef += op.mode == LM_AMODE_FEF;
	}
	LM_CHECK(undefined == (1024 - 56) * 8);
	LM_CHECK(unverified == 24 * 8);
	LM_CHECK(fef == 4 * 1024 * 8);
}

/*
 * Every two-halfword first word with every second halfword decodes into
 * the closed sets, with a name for every legal result (6.8 million pairs;
 * one-halfword words ignore the second halfword).
 */
LM_TEST(decode_is_total_over_every_two_halfword_pair)
{
	unsigned w, e, pairs = 0, bad = 0;

	for (w = 0; w <= 0xffff; w++) {
		if (lm_insn_length((uint16_t)w) != 2)
			continue;
		for (e = 0; e <= 0xffff; e++) {
			lm_op_t op = lm_decode((uint16_t)w, (uint16_t)e);
			pairs++;
			if (op.form > LM_FORM_NONE || op.status > LM_OP_INVALID ||
			    op.len != 2 || op.ext != e || op.mode >= LM_AMODE_COUNT ||
			    (op.status == LM_OP_LEGAL && op.name == NULL))
				bad++;
		}
	}
	LM_CHECK(pairs == 104u * 65536u);
	LM_CHECK(bad == 0);
}

LM_TEST(decode_main_form_names_destination_and_address)
{
	lm_op_t op = lm_decode(wide(2, 1, addr(5, 3)), 0);

	LM_CHECK(op.form == LM_FORM_MAIN && op.status == LM_OP_LEGAL);
	LM_CHECK(same(op.name, "MOVE") && op.opcode == 2 && op.dest == 1);
	LM_CHECK(op.mode == LM_AMODE_LOCAL && op.reg == 5 && op.index == 3);
	LM_CHECK(op.len == 1 && op.ext == 0 && !op.unverified);

	op = lm_decode(wide(8, 3, addr(6, 63)), 0);
	LM_CHECK(same(op.name, "CAAR") && op.mode == LM_AMODE_ARG && op.index == 63);
}

LM_TEST(decode_fef_one_word_index_is_the_whole_displacement)
{
	lm_op_t op = lm_decode(wide(0, 0, addr(2, 5)), 0);

	LM_CHECK(same(op.name, "CALL") && op.mode == LM_AMODE_FEF);
	LM_CHECK(op.reg == 2 && op.offset == 5 && op.index == 133);
	op = lm_decode(wide(1, 2, addr(4, 9)), 0);
	LM_CHECK(same(op.name, "CALL0") && op.mode == LM_AMODE_QAQT && op.index == 9);
}

LM_TEST(decode_register_7_modes)
{
	lm_op_t op = lm_decode(wide(2, 0, addr(7, 31)), 0);

	LM_CHECK(op.mode == LM_AMODE_SELF && op.index == 31 && !op.unverified);
	op = lm_decode(wide(2, 0, addr(7, 40)), 0);
	LM_CHECK(op.mode == LM_AMODE_SELF_MAP && op.index == 8 && op.unverified);
	op = lm_decode(wide(2, 0, addr(7, 56)), 0);
	LM_CHECK(op.mode == LM_AMODE_UNDEFINED && op.status == LM_OP_UNDEFINED);
	op = lm_decode(wide(2, 0, addr(7, 63)), 0);
	LM_CHECK(op.mode == LM_AMODE_PDL_POP && op.status == LM_OP_LEGAL);
}

LM_TEST(decode_extended_address_reads_the_second_halfword)
{
	lm_op_t op = lm_decode(wide(2, 1, 510), ext_addr(5, 700));

	LM_CHECK(op.len == 2 && op.ext == ext_addr(5, 700));
	LM_CHECK(op.mode == LM_AMODE_LOCAL && op.reg == 5 && op.offset == 700);
	LM_CHECK(op.index == 700 && op.status == LM_OP_LEGAL);

	op = lm_decode(wide(2, 1, 510), ext_addr(0, 1023));
	LM_CHECK(op.mode == LM_AMODE_FEF && op.index == 1023);
	op = lm_decode(subop(11, 7, 510), ext_addr(7, 100));
	LM_CHECK(same(op.name, "POP") && op.len == 2);
	LM_CHECK(op.mode == LM_AMODE_UNDEFINED && op.status == LM_OP_UNDEFINED);

	/* One-halfword instructions ignore the next halfword. */
	op = lm_decode(wide(2, 1, 509), 0xffff);
	LM_CHECK(op.len == 1 && op.ext == 0 && op.mode == LM_AMODE_UNDEFINED);
	/* ND4 is never extended: displacement 510 is register 7 offset 62. */
	op = lm_decode(subop(14, 5, 510), 0);
	LM_CHECK(op.len == 1 && op.status == LM_OP_UNDEFINED);
}

LM_TEST(decode_sub_opcode_forms)
{
	lm_op_t op = lm_decode(subop(9, 1, addr(6, 1)), 0);

	LM_CHECK(op.form == LM_FORM_ND1 && same(op.name, "+") && op.opcode == 25);
	LM_CHECK(op.sub == 1 && op.mode == LM_AMODE_ARG && op.index == 1);
	op = lm_decode(subop(10, 3, addr(5, 0)), 0);
	LM_CHECK(op.form == LM_FORM_ND2 && same(op.name, "EQ"));
	op = lm_decode(subop(11, 0, addr(5, 0)), 0);
	LM_CHECK(op.form == LM_FORM_ND3 && same(op.name, "BIND-OBSOLETE?"));
	op = lm_decode(subop(11, 7, addr(5, 0)), 0);
	LM_CHECK(same(op.name, "POP") && op.opcode == 27);
}

LM_TEST(decode_nd4_cases)
{
	lm_op_t op = lm_decode(subop(14, 3, 17), 0);

	LM_CHECK(op.form == LM_FORM_ND4 && same(op.name, "PUSH-NUMBER"));
	LM_CHECK(op.mode == LM_AMODE_NONE && op.status == LM_OP_LEGAL);
	op = lm_decode(subop(14, 6, addr(5, 2)), 0);
	LM_CHECK(same(op.name, "PUSH-CDR-STORE-CAR-IF-CONS"));
	LM_CHECK(op.mode == LM_AMODE_LOCAL && op.index == 2);
	op = lm_decode(subop(14, 7, 0), 0);
	LM_CHECK(op.name == NULL && op.status == LM_OP_UNDEFINED);
}

LM_TEST(decode_short_branches)
{
	lm_op_t op = lm_decode(subop(12, 1, 5), 0);

	LM_CHECK(op.form == LM_FORM_BRANCH && same(op.name, "BR-NIL"));
	LM_CHECK(op.branch_disp == 5 && op.branch_target == 6 && op.len == 1);
	op = lm_decode(subop(12, 0, 255), 0);
	LM_CHECK(op.branch_disp == 255 && !op.unverified);
	op = lm_decode(subop(12, 0, 510), 0);
	LM_CHECK(op.branch_disp == -2 && op.branch_target == -1);
	LM_CHECK(op.len == 1 && !op.unverified);
	/* 256: negative for the microcode, positive for the disassembler. */
	op = lm_decode(subop(12, 6, 256), 0);
	LM_CHECK(same(op.name, "BR-NOT-ATOM") && op.branch_disp == -256);
	LM_CHECK(op.unverified && op.status == LM_OP_LEGAL);
	op = lm_decode(subop(12, 7, 3), 0);
	LM_CHECK(same(op.name, "BR-ILL-7") && op.status == LM_OP_INVALID);
}

LM_TEST(decode_long_branches)
{
	lm_op_t op = lm_decode(subop(12, 2, 511), 0xfffe);

	LM_CHECK(op.len == 2 && same(op.name, "BR-NOT-NIL"));
	LM_CHECK(op.branch_disp == -2 && op.branch_target == 0);
	op = lm_decode(subop(12, 0, 511), 0x7fff);
	LM_CHECK(op.branch_disp == 32767 && op.branch_target == 32769);
	op = lm_decode(subop(12, 0, 511), 0x8000);
	LM_CHECK(op.branch_disp == -32768 && !op.unverified);
	LM_CHECK(lm_insn_length(subop(12, 0, 511)) == 2);
	LM_CHECK(lm_insn_length(subop(12, 0, 510)) == 1);
}

LM_TEST(decode_misc_table_entries_and_bounds)
{
	lm_op_t op = lm_decode(misc(162, 1), 0);

	LM_CHECK(op.form == LM_FORM_MISC && same(op.name, "M-CAR"));
	LM_CHECK(op.misc == 162 && op.dest == 1 && op.opcode == 13);
	/* The highest MISC number and the lowest and highest MISC1 ones. */
	op = lm_decode(misc(511, 0), 0);
	LM_CHECK(same(op.name, "TYPEP-STRUCTURE-OR-FLAVOR") && op.len == 1);
	op = lm_decode(misc(512, 0), 0);
	LM_CHECK(same(op.name, "FIXNUMP") && op.opcode == 29 && op.misc == 512);
	op = lm_decode(misc(590, 2), 0);
	LM_CHECK(same(op.name, "%LAMBDA-SDU-QUAD-SLOT") && op.status == LM_OP_LEGAL);
	/* Gaps and the numbers past the table. */
	LM_CHECK(lm_decode(misc(160, 0), 0).status == LM_OP_UNDEFINED);
	LM_CHECK(lm_decode(misc(263, 0), 0).status == LM_OP_UNDEFINED);
	LM_CHECK(lm_decode(misc(547, 0), 0).status == LM_OP_UNDEFINED);
	LM_CHECK(lm_decode(misc(591, 0), 0).status == LM_OP_UNDEFINED);
	op = lm_decode(misc(1023, 3), 0);
	LM_CHECK(op.status == LM_OP_UNDEFINED && op.misc == 1023 && op.name == NULL);
}

LM_TEST(decode_misc_conflicts_are_unverified)
{
	lm_op_t op = lm_decode(misc(361, 1), 0);

	LM_CHECK(same(op.name, "ARRAY-LENGTH/ARRAY-TOTAL-SIZE") && op.unverified);
	LM_CHECK(op.status == LM_OP_LEGAL);
	op = lm_decode(misc(510, 1), 0);
	LM_CHECK(same(op.name, "NAMED-STRUCTURE-P/NAMED-STRUCTURE-SYMBOL"));
	LM_CHECK(op.unverified && op.len == 1);
	LM_CHECK(!lm_decode(misc(219, 1), 0).unverified); /* aliases */
}

LM_TEST(decode_misc_special_ranges)
{
	lm_op_t op = lm_decode(misc(0, 1), 0);

	LM_CHECK(same(op.name, "AR-1") && op.operand == 0);
	op = lm_decode(misc(35, 1), 0); /* %INSTANCE-REF: index + 1 */
	LM_CHECK(same(op.name, "%INSTANCE-REF") && op.operand == 4);
	op = lm_decode(misc(127, 1), 0);
	LM_CHECK(same(op.name, "UNUSED-AREFI-7") && op.operand == 15);
	op = lm_decode(misc(128, 0), 0);
	LM_CHECK(same(op.name, "UNBIND") && op.operand == 1);
	op = lm_decode(misc(143, 0), 0);
	LM_CHECK(same(op.name, "UNBIND") && op.operand == 16);
	op = lm_decode(misc(144, 0), 0);
	LM_CHECK(same(op.name, "PDL-POP") && op.operand == 0);
	op = lm_decode(misc(159, 0), 0);
	LM_CHECK(same(op.name, "PDL-POP") && op.operand == 15);
	op = lm_decode(misc(304, 2), 0);
	LM_CHECK(same(op.name, "TRUNCATE") && op.dest_selects);
	op = lm_decode(misc(328, 3), 0);
	LM_CHECK(same(op.name, "ROUND") && op.dest_selects);
}

LM_TEST(decode_arefi_selects_by_register)
{
	lm_op_t op = lm_decode(wide(16, 1, addr(0, 5)), 0);

	LM_CHECK(op.form == LM_FORM_AREFI && same(op.name, "AR-1"));
	LM_CHECK(op.sub == 0 && op.operand == 5 && op.dest == 1);
	op = lm_decode(wide(16, 0, addr(2, 5)), 0);
	LM_CHECK(same(op.name, "%INSTANCE-REF") && op.operand == 6);
	op = lm_decode(wide(16, 0, addr(6, 63)), 0);
	LM_CHECK(same(op.name, "SET-%INSTANCE-REF") && op.operand == 64);
	/*
	 * Displacement 510 makes it two halfwords (narrow opcode 0); REG and
	 * DISP then come from the second halfword, as for any extended address.
	 */
	op = lm_decode(wide(16, 2, 510), ext_addr(5, 3));
	LM_CHECK(op.len == 2 && same(op.name, "SET-ARRAY-LEADER"));
	LM_CHECK(op.sub == 5 && op.operand == 3 && op.dest == 2);
}

LM_TEST(decode_invalid_and_zero_words)
{
	unsigned ops[] = {15, 17, 24, 31}, i;
	lm_op_t op = lm_decode(0, 0);

	LM_CHECK(op.form == LM_FORM_ZERO && op.status == LM_OP_UNDEFINED);
	for (i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
		op = lm_decode(wide(ops[i], 2, 77), 0);
		LM_CHECK(op.form == LM_FORM_NONE && op.status == LM_OP_INVALID);
		LM_CHECK(op.name == NULL && op.opcode == ops[i]);
	}
}

LM_TEST(misc_info_bounds)
{
	const lm_misc_info_t *info = lm_misc_info(286);

	LM_CHECK(info != NULL && same(info->name, "LIST"));
	LM_CHECK(info != NULL && info->arguments == 0 && info->rest_arguments == 1);
	info = lm_misc_info(162);
	LM_CHECK(info != NULL && info->rest_arguments == -1);
	LM_CHECK(lm_misc_info(127) == NULL);
	LM_CHECK(lm_misc_info(128) != NULL);
	LM_CHECK(lm_misc_info(160) == NULL);
	LM_CHECK(lm_misc_info(590) != NULL);
	LM_CHECK(lm_misc_info(591) == NULL);
	LM_CHECK(lm_misc_info(0xffffffffu) == NULL);
}

LM_TEST(amode_names)
{
	LM_CHECK(same(lm_amode_name(LM_AMODE_SELF_MAP), "SELF-MAP"));
	LM_CHECK(lm_amode_name(LM_AMODE_NONE) == NULL);
	LM_CHECK(lm_amode_name(LM_AMODE_UNDEFINED) == NULL);
	LM_CHECK(lm_amode_name(LM_AMODE_COUNT) == NULL);
	LM_CHECK(lm_amode_name((lm_amode_t)200) == NULL);
}

static int formats_as(uint16_t word, uint16_t next, uint32_t pc, const char *want)
{
	char buf[128];
	lm_op_t op = lm_decode(word, next);
	size_t n = lm_insn_format(buf, sizeof(buf), &op, pc);

	return n == strlen(want) && strcmp(buf, want) == 0;
}

LM_TEST(format_prints_each_form)
{
	LM_CHECK(formats_as(wide(2, 1, addr(5, 3)), 0, 0,
	    "042503        MOVE D-PDL LOCAL|3"));
	LM_CHECK(formats_as(wide(2, 1, 510), ext_addr(5, 700), 0,
	    "042776 012574 MOVE D-PDL LOCAL|1274"));
	LM_CHECK(formats_as(wide(2, 0, addr(7, 40)), 0, 0,
	    "002750        MOVE D-IGNORE SELF-MAP|10 ; unverified"));
	LM_CHECK(formats_as(wide(2, 0, addr(7, 57)), 0, 0,
	    "002771        MOVE D-IGNORE 7|71 ; undefined"));
	LM_CHECK(formats_as(subop(12, 1, 5), 0, 0100, "034005        BR-NIL 106"));
	LM_CHECK(formats_as(subop(12, 0, 511), 0xfffe, 0, "014777 177776 BR 0"));
	LM_CHECK(formats_as(subop(12, 0, 510), 0, 0, "014776        BR -1"));
	LM_CHECK(formats_as(subop(12, 7, 3), 0, 0,
	    "174003        BR-ILL-7 ; invalid"));
	LM_CHECK(formats_as(misc(162, 1), 0, 0, "055242        M-CAR D-PDL #242"));
	LM_CHECK(formats_as(misc(143, 0), 0, 0, "015217        UNBIND D-IGNORE 20 #217"));
	LM_CHECK(formats_as(misc(304, 2), 0, 0,
	    "115460        TRUNCATE INTERNAL-FLOOR-1 #460"));
	LM_CHECK(formats_as(misc(361, 0), 0, 0,
	    "015551        ARRAY-LENGTH/ARRAY-TOTAL-SIZE D-IGNORE #551 ; unverified"));
	LM_CHECK(formats_as(misc(160, 0), 0, 0,
	    "015240        (none) D-IGNORE #240 ; undefined"));
	LM_CHECK(formats_as(wide(16, 1, addr(2, 5)), 0, 0,
	    "060205        %INSTANCE-REF D-PDL 6"));
	LM_CHECK(formats_as(subop(14, 3, 17), 0, 0, "076021        PUSH-NUMBER"));
	LM_CHECK(formats_as(0, 0, 0, "000000        (none) ; undefined"));
	LM_CHECK(formats_as(wide(31, 3, 0), 0, 0, "177000        (none) ; invalid"));
}

LM_TEST(format_truncates_within_the_buffer)
{
	char buf[16];
	lm_op_t op = lm_decode(wide(2, 1, addr(5, 3)), 0);
	const char *full = "042503        MOVE D-PDL LOCAL|3";
	size_t n, size;

	LM_CHECK(lm_insn_format(NULL, 0, &op, 0) == strlen(full));
	for (size = 1; size <= sizeof(buf); size++) {
		memset(buf, 'X', sizeof(buf));
		n = lm_insn_format(buf, size, &op, 0);
		LM_CHECK(n == strlen(full));
		LM_CHECK(strlen(buf) == size - 1);
		LM_CHECK(strncmp(buf, full, size - 1) == 0);
		if (size < sizeof(buf))
			LM_CHECK(buf[size] == 'X');
	}
}

LM_TEST(format_fits_every_encoding_in_a_line)
{
	char buf[128];
	unsigned w, bad = 0;

	for (w = 0; w <= 0xffff; w++) {
		lm_op_t op = lm_decode((uint16_t)w, 0xffff);
		size_t n = lm_insn_format(buf, sizeof(buf), &op, 0xffffffffu);
		if (n >= sizeof(buf) || strlen(buf) != n)
			bad++;
	}
	LM_CHECK(bad == 0);
}

LM_TEST(insn_opcode_is_the_disassembler_opcode)
{
	/* The narrow field from 9 up; the wide field below 9 (AREFI is 16). */
	LM_CHECK(lm_insn_opcode((uint16_t)(2u << 9)) == 2);
	LM_CHECK(lm_insn_opcode((uint16_t)(16u << 9)) == 16);
	LM_CHECK(lm_insn_opcode((uint16_t)(24u << 9)) == 24);
	LM_CHECK(lm_insn_opcode((uint16_t)(9u << 9)) == 9);
	LM_CHECK(lm_insn_opcode((uint16_t)(25u << 9)) == 9);
	LM_CHECK(lm_insn_opcode((uint16_t)((29u << 9) | 0777u)) == 13);
	for (uint32_t w = 0; w < 0x10000u; w++) {
		lm_op_t op = lm_decode((uint16_t)w, 0);

		if (op.form == LM_FORM_AREFI)
			LM_CHECK(lm_insn_opcode((uint16_t)w) == 16);
		if (op.form == LM_FORM_MISC)
			LM_CHECK(lm_insn_opcode((uint16_t)w) == 13);
	}
}
