/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The FEF reader and disassembler. The FEFs are synthetic, built from the
 * fef table's layout (include/lm/fef_layout.h) and the word table; the
 * instructions use the encodings the decoder's own tests establish.
 */

#include <string.h>

#include "lm/fef.h"
#include "lm/fef_layout.h"
#include "lm_test.h"

/* Words at consecutive virtual addresses from `base`; any other address,
 * or the one at `fail` when it is set, cannot be read. */
typedef struct image {
	uint32_t base;
	uint32_t count;
	lm_q_t   words[16];
	bool     fails;
	uint32_t fail;
} image_t;

static int read_image(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	const image_t *im = ctx;

	if (vaddr < im->base || vaddr - im->base >= im->count ||
	    (im->fails && vaddr == im->fail))
		return -1;
	*out = im->words[vaddr - im->base];
	return 0;
}

static lm_word_reader_t reader(image_t *im)
{
	return (lm_word_reader_t){read_image, im};
}

static lm_q_t q(uint32_t data_type, uint32_t pointer)
{
	return (data_type << LM_Q_DATA_TYPE_POS) | (pointer & LM_Q_POINTER_MASK);
}

static lm_q_t header(uint32_t type, uint32_t start_pc, uint32_t flags)
{
	return q(LM_DTP_HEADER, (type << LM_HEADER_TYPE_FIELD_POS) | flags |
	    (start_pc << LM_FEF_START_PC_POS));
}

static lm_q_t halves(uint16_t even, uint16_t odd)
{
	return ((lm_q_t)odd << LM_FEF_ODD_PC_POS) | ((lm_q_t)even << LM_FEF_EVEN_PC_POS);
}

static lm_q_t misc_word(uint32_t locals, uint32_t adl_origin, uint32_t adl_length)
{
	return q(LM_DTP_FIX, (locals << LM_FEFHI_MS_LOCAL_BLOCK_LENGTH_POS) |
	    (adl_origin << LM_FEFHI_MS_ARG_DESC_ORG_POS) |
	    (adl_length << LM_FEFHI_MS_BIND_DESC_LENGTH_POS));
}

/* Instruction encodings, as in test_decode.c. */
static uint16_t wide(unsigned op, unsigned dest, unsigned disp)
{
	return (uint16_t)((dest << 14) | (op << 9) | disp);
}

static uint16_t subop(unsigned narrow, unsigned sub, unsigned disp)
{
	return (uint16_t)((sub << 13) | (narrow << 9) | disp);
}

static uint16_t ext_addr(unsigned reg, unsigned offset)
{
	return (uint16_t)((reg << 6) | (offset & 63) | ((offset >> 6) << 9));
}

#define MOVE_PDL_FEF(i) wide(2, 1, (i))         /* MOVE D-PDL FEF|i, i < 0100 */
#define MOVE_PDL_EXT wide(2, 1, 510)            /* MOVE D-PDL, extended address */
#define LONG_BR subop(12, 0, 511)               /* BR, long */
#define BR_NIL(d) subop(12, 1, (d))             /* BR-NIL to PC + d + 1 */
#define BR_ILL_7 subop(12, 7, 3)                /* invalid */

/*
 * A twelve-word FEF at 01000: header, an ADL of one word at word 6, and
 * code from PC 14 (word 7) to the limit PC 23, the odd half of the last
 * word being zero.
 */
static image_t sample(void)
{
	image_t im = {.base = 01000, .count = 12};

	im.words[LM_FEFHI_IPC] = header(LM_HEADER_TYPE_FEF, 14, 0);
	im.words[LM_FEFHI_STORAGE_LENGTH] = q(LM_DTP_FIX, 12);
	im.words[LM_FEFHI_FCTN_NAME] = q(LM_DTP_SYMBOL, 01234);
	im.words[LM_FEFHI_FAST_ARG_OPT] = q(LM_DTP_FIX, 0);
	im.words[LM_FEFHI_SV_BITMAP] = q(LM_DTP_FIX, 0);
	im.words[LM_FEFHI_MISC] = misc_word(2, 6, 1);
	im.words[6] = q(LM_DTP_FIX, 0);
	im.words[7] = halves(MOVE_PDL_FEF(LM_FEFHI_FCTN_NAME), MOVE_PDL_EXT);
	im.words[8] = halves(ext_addr(5, 700), LONG_BR);
	im.words[9] = halves(0xfffe, BR_ILL_7);
	im.words[10] = halves(0, BR_NIL(5));
	im.words[11] = halves(MOVE_PDL_FEF(020), 0);
	return im;
}

LM_TEST(fef_open_reads_the_header_facts)
{
	image_t im = sample();
	lm_fef_t fef;

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(fef.addr == 01000 && fef.length == 12);
	LM_CHECK(fef.start_pc == 14 && fef.limit_pc == 23);
	LM_CHECK(fef.name == q(LM_DTP_SYMBOL, 01234));
	LM_CHECK(!fef.no_adl && !fef.fast_arg && !fef.specials_bound && !fef.self_mapping);
	LM_CHECK(fef.local_block_length == 2);
	LM_CHECK(fef.adl_origin == 6 && fef.adl_length == 1);
	LM_CHECK(fef.unverified == (LM_FEF_ADL_BOUNDS_UNVERIFIED != 0));
}

LM_TEST(fef_limit_pc_keeps_a_nonzero_last_halfword)
{
	image_t im = sample();
	lm_fef_t fef;

	im.words[11] = halves(0, 1);
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(fef.limit_pc == 24);
}

LM_TEST(fef_open_reads_flags_and_the_fast_argument_option)
{
	image_t im = sample();
	lm_fef_t fef;

	im.words[0] = header(LM_HEADER_TYPE_FEF, 14, LM_FEFH_NO_ADL_MASK |
	    LM_FEFH_FAST_ARG_MASK | LM_FEFH_SV_BIND_MASK |
	    LM_FEFH_GET_SELF_MAPPING_TABLE_MASK);
	im.words[LM_FEF_FAST_ARG_WORD] = q(LM_DTP_FIX,
	    (1u << LM_ARG_DESC_MIN_ARGS_POS) | (3u << LM_ARG_DESC_MAX_ARGS_POS));
	/* With no ADL its bounds are neither read nor checked. */
	im.words[LM_FEF_ADL_WORD] = misc_word(2, 0, 0377);
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(fef.no_adl && fef.fast_arg && fef.specials_bound && fef.self_mapping);
	LM_CHECK(fef.fast_min_args == 1 && fef.fast_max_args == 3);
	LM_CHECK(fef.adl_origin == 0 && fef.adl_length == 0 && !fef.unverified);
}

static lm_fef_error_t open_with(image_t im, uint32_t addr)
{
	lm_fef_t fef;

	return lm_fef_open(reader(&im), addr, &fef);
}

LM_TEST(fef_open_rejects_bad_headers)
{
	image_t im = sample();

	im.words[0] = q(LM_DTP_FIX, 14);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EDATA_TYPE);
	im.words[0] = header(LM_HEADER_TYPE_ARRAY_LEADER, 14, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EHEADER_TYPE);
	im.words[0] = header(LM_HEADER_TYPE_COUNT, 14, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EHEADER_TYPE);
	im.words[0] = header(LM_HEADER_TYPE_FAST_FEF_FIXED_ARGS_NO_LOCALS, 14, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EFAST_FEF);
	im.words[0] = header(LM_HEADER_TYPE_FAST_FEF_VAR_ARGS_WITH_LOCALS, 14, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EFAST_FEF);
}

LM_TEST(fef_open_rejects_bad_lengths_and_extents)
{
	image_t im = sample();

	LM_CHECK(open_with(im, LM_Q_POINTER_MASK + 1) == LM_FEF_EADDRESS);
	LM_CHECK(open_with(im, 0xffffffffu) == LM_FEF_EADDRESS);
	LM_CHECK(open_with(im, 0777) == LM_FEF_EREAD);

	im.words[1] = q(LM_DTP_FIX, LM_FEF_HEADER_LENGTH);
	LM_CHECK(open_with(im, 01000) == LM_FEF_ESHORT);
	im.words[1] = q(LM_DTP_FIX, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_ESHORT);

	/* The length runs past the image: the last word is unreadable. */
	im.words[1] = q(LM_DTP_FIX, 13);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EREAD);

	/* Near the top of the address space. */
	im = sample();
	im.base = LM_Q_POINTER_MASK - 11;
	LM_CHECK(open_with(im, im.base) == LM_FEF_OK);
	im.words[1] = q(LM_DTP_FIX, 13);
	LM_CHECK(open_with(im, im.base) == LM_FEF_EEXTENT);
	im.words[1] = q(LM_DTP_FIX, LM_Q_POINTER_MASK);
	LM_CHECK(open_with(im, im.base) == LM_FEF_EEXTENT);
	im.base = LM_Q_POINTER_MASK - (LM_FEF_HEADER_LENGTH - 1);
	LM_CHECK(open_with(im, im.base) == LM_FEF_EEXTENT);
	im.base = LM_Q_POINTER_MASK;
	LM_CHECK(open_with(im, im.base) == LM_FEF_EEXTENT);
}

LM_TEST(fef_open_rejects_a_start_pc_outside_the_code)
{
	image_t im = sample();

	im.words[0] = header(LM_HEADER_TYPE_FEF, 2 * LM_FEF_HEADER_LENGTH - 1, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_ESTART_PC);
	im.words[0] = header(LM_HEADER_TYPE_FEF, 0, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_ESTART_PC);
	im.words[0] = header(LM_HEADER_TYPE_FEF, 23, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_ESTART_PC);
	im.words[0] = header(LM_HEADER_TYPE_FEF, LM_FEF_START_PC_MASK, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_ESTART_PC);
	im.words[0] = header(LM_HEADER_TYPE_FEF, 22, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_OK);
	im.words[0] = header(LM_HEADER_TYPE_FEF, 2 * LM_FEF_HEADER_LENGTH, 0);
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 0, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_OK);
}

LM_TEST(fef_open_rejects_an_adl_outside_the_boxed_words)
{
	image_t im = sample();

	im.words[LM_FEF_ADL_WORD] = misc_word(0, LM_FEF_HEADER_LENGTH - 1, 1);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_ORIGIN);
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 6, 2);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 0377, 0377);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
	/* An empty ADL's origin is not used. */
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 0377, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_OK);
}

/*
 * Entry by the ADL (instruction contract 14.6) reads the ADL whenever the
 * fast argument option is off, NO-ADL or not, so the decoder checks it
 * then; with the fast argument option on nothing reads it.
 */
LM_TEST(fef_open_checks_the_adl_entry_reads_despite_no_adl)
{
	image_t im = sample();

	im.words[LM_FEFHI_IPC] = header(LM_HEADER_TYPE_FEF, 14,
	    LM_FEFH_NO_ADL_MASK);
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 7, 1);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 6, 1);
	LM_CHECK(open_with(im, 01000) == LM_FEF_OK);
	im.words[LM_FEFHI_IPC] = header(LM_HEADER_TYPE_FEF, 14,
	    LM_FEFH_NO_ADL_MASK | LM_FEFH_FAST_ARG_MASK);
	im.words[LM_FEF_ADL_WORD] = misc_word(0, 0377, 0377);
	LM_CHECK(open_with(im, 01000) == LM_FEF_OK);
}

/*
 * ADL entry codes (fef.dl fef_code, sections fef_adl_arg_syntax and
 * fef_adl_init_options).
 */
#define SYNTAX_REQ 0u
#define SYNTAX_OPT 1u /* FEF-ARG-OPT */
#define SYNTAX_AUX 3u /* FEF-ARG-AUX */
#define INIT_NIL 1u   /* FEF-INI-NIL: no init word */
#define INIT_PNTR 2u  /* FEF-INI-PNTR: an init word */
#define INIT_OPT_SA 4u

static lm_q_t adl_entry(bool named, uint32_t syntax, uint32_t init)
{
	return q(LM_DTP_FIX, (named ? LM_FEF_ADL_NAME_PRESENT_CODE << LM_FEF_NAME_PRESENT_POS : 0u) |
	    (syntax << LM_FEF_ARG_SYNTAX_POS) | (init << LM_FEF_INIT_OPTION_POS));
}

/*
 * A sixteen-word FEF at 01000 whose ADL at word 6 has three entries: a
 * named required argument (words 6-7), a named optional argument with an
 * initial value (8-10) and an unnamed aux variable initialized to NIL
 * (11). The code runs from word 12, PC 24, to PC 32.
 */
static image_t adl_sample(void)
{
	image_t im = {.base = 01000, .count = 16};

	im.words[LM_FEFHI_IPC] = header(LM_HEADER_TYPE_FEF, 24, 0);
	im.words[LM_FEFHI_STORAGE_LENGTH] = q(LM_DTP_FIX, 16);
	im.words[LM_FEFHI_FCTN_NAME] = q(LM_DTP_SYMBOL, 01234);
	im.words[LM_FEFHI_MISC] = misc_word(0, 6, 3);
	im.words[6] = adl_entry(true, SYNTAX_REQ, 0);
	im.words[7] = q(LM_DTP_SYMBOL, 0100);
	im.words[8] = adl_entry(true, SYNTAX_OPT, INIT_PNTR);
	im.words[9] = q(LM_DTP_SYMBOL, 0200);
	im.words[10] = q(LM_DTP_FIX, 7);
	im.words[11] = adl_entry(false, SYNTAX_AUX, INIT_NIL);
	for (uint32_t w = 12; w < 16; w++)
		im.words[w] = halves(MOVE_PDL_FEF(1), MOVE_PDL_FEF(1));
	return im;
}

typedef struct adl_seen {
	lm_fef_adl_entry_t entries[4];
	uint32_t count;
	uint32_t stop_after; /* 0: never stop */
} adl_seen_t;

static int record_adl(void *ctx, const lm_fef_adl_entry_t *e)
{
	adl_seen_t *seen = ctx;

	if (seen->count < 4)
		seen->entries[seen->count] = *e;
	seen->count++;
	return seen->stop_after != 0 && seen->count == seen->stop_after;
}

LM_TEST(fef_adl_walk_steps_past_name_and_init_words)
{
	image_t im = adl_sample();
	adl_seen_t seen = {0};
	lm_fef_t fef;

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(fef.adl_origin == 6 && fef.adl_length == 3 && fef.adl_end == 12);
	LM_CHECK(lm_fef_walk_adl(&fef, record_adl, &seen) == LM_FEF_OK);
	LM_CHECK(seen.count == 3);
	LM_CHECK(seen.entries[0].number == 0 && seen.entries[0].index == 6);
	LM_CHECK(seen.entries[0].has_name && !seen.entries[0].has_init);
	LM_CHECK(seen.entries[0].name == q(LM_DTP_SYMBOL, 0100));
	LM_CHECK(seen.entries[1].index == 8 && seen.entries[1].has_name && seen.entries[1].has_init);
	LM_CHECK(seen.entries[1].name == q(LM_DTP_SYMBOL, 0200));
	LM_CHECK(seen.entries[1].init == q(LM_DTP_FIX, 7));
	LM_CHECK(seen.entries[2].index == 11 && !seen.entries[2].has_name && !seen.entries[2].has_init);
	LM_CHECK(seen.entries[2].entry == adl_entry(false, SYNTAX_AUX, INIT_NIL));

	/* An init option with data takes no word for a required argument. */
	im.words[11] = adl_entry(false, SYNTAX_REQ, INIT_PNTR);
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK && fef.adl_end == 12);
}

LM_TEST(fef_adl_walk_must_end_before_the_code)
{
	image_t im = adl_sample();

	/* One entry more, or a name or init word more, reaches word 12. */
	im.words[LM_FEFHI_MISC] = misc_word(0, 6, 4);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
	im = adl_sample();
	im.words[11] = adl_entry(true, SYNTAX_AUX, INIT_NIL);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
	im.words[11] = adl_entry(false, SYNTAX_AUX, INIT_OPT_SA);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
	/* The same walk fits once the code starts a word later. */
	im.words[LM_FEFHI_IPC] = header(LM_HEADER_TYPE_FEF, 26, 0);
	LM_CHECK(open_with(im, 01000) == LM_FEF_OK);

	im = adl_sample();
	im.words[LM_FEFHI_MISC] = misc_word(0, LM_FEF_HEADER_LENGTH - 1, 3);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_ORIGIN);
	im.words[LM_FEFHI_MISC] = misc_word(0, 12, 1);
	LM_CHECK(open_with(im, 01000) == LM_FEF_EADL_END);
}

LM_TEST(fef_adl_walk_reports_an_unreadable_word_and_a_stop)
{
	image_t im = adl_sample();
	adl_seen_t seen = {.stop_after = 2};
	lm_fef_t fef;

	im.fails = true;
	im.fail = 01000 + 10;
	LM_CHECK(open_with(im, 01000) == LM_FEF_EREAD);

	im.fails = false;
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_walk_adl(&fef, record_adl, &seen) == LM_FEF_ESTOPPED);
	LM_CHECK(seen.count == 2);

	/* An ADL no entry reads (NO-ADL and FAST-ARG) is not walked. */
	im.words[LM_FEFHI_IPC] = header(LM_HEADER_TYPE_FEF, 24,
	    LM_FEFH_NO_ADL_MASK | LM_FEFH_FAST_ARG_MASK);
	seen = (adl_seen_t){0};
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_walk_adl(&fef, record_adl, &seen) == LM_FEF_OK && seen.count == 0);
}

LM_TEST(fef_open_reports_each_unreadable_header_word)
{
	uint32_t w;

	for (w = 0; w < 12; w++) {
		image_t im = sample();
		lm_fef_error_t e;

		im.fails = true;
		im.fail = 01000 + w;
		e = open_with(im, 01000);
		/* Read: the header, length, name and misc words, the ADL's one
		 * entry (word 6) and the last word; the fast argument option only
		 * when the header flags it. */
		LM_CHECK(e == ((w <= LM_FEFHI_FCTN_NAME || w == LM_FEFHI_MISC ||
		    w == 6 || w == 11) ? LM_FEF_EREAD : LM_FEF_OK));
	}
}

LM_TEST(fef_fetch_and_word_stay_inside_the_fef)
{
	image_t im = sample();
	lm_fef_t fef;
	uint16_t h;
	lm_q_t w;

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_fetch(&fef, 14, &h) == LM_FEF_OK && h == MOVE_PDL_FEF(2));
	LM_CHECK(lm_fef_fetch(&fef, 15, &h) == LM_FEF_OK && h == MOVE_PDL_EXT);
	LM_CHECK(lm_fef_fetch(&fef, 22, &h) == LM_FEF_OK && h == MOVE_PDL_FEF(020));
	LM_CHECK(lm_fef_fetch(&fef, 13, &h) == LM_FEF_EPC);
	LM_CHECK(lm_fef_fetch(&fef, 23, &h) == LM_FEF_EPC);
	LM_CHECK(lm_fef_fetch(&fef, 0xffffffffu, &h) == LM_FEF_EPC);
	LM_CHECK(lm_fef_word(&fef, 11, &w) == LM_FEF_OK && w == im.words[11]);
	LM_CHECK(lm_fef_word(&fef, 12, &w) == LM_FEF_EINDEX);
	LM_CHECK(lm_fef_word(&fef, 0xffffffffu, &w) == LM_FEF_EINDEX);
	im.fails = true;
	im.fail = 01000 + 7;
	LM_CHECK(lm_fef_fetch(&fef, 14, &h) == LM_FEF_EREAD);
}

/* Collects disassembly lines into one newline-separated text. */
typedef struct listing {
	char     text[2048];
	size_t   len;
	unsigned lines, stop_after;
} listing_t;

static int collect(void *ctx, uint32_t pc, uint32_t next, const char *line)
{
	listing_t *l = ctx;
	size_t n = strlen(line);

	LM_CHECK(next > pc);
	if (l->len + n + 1 < sizeof(l->text)) {
		memcpy(l->text + l->len, line, n);
		l->text[l->len + n] = '\n';
		l->len += n + 1;
		l->text[l->len] = '\0';
	}
	l->lines++;
	return l->stop_after != 0 && l->lines >= l->stop_after;
}

LM_TEST(fef_disassemble_prints_every_instruction)
{
	image_t im = sample();
	lm_fef_t fef;
	listing_t l = {0};

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_disassemble(&fef, NULL, collect, &l) == LM_FEF_OK);
	LM_CHECK(strcmp(l.text,
	    "16  042002        MOVE D-PDL FEF|2 ; FEF|2 %FEFHI-FCTN-NAME: dtp 3 pointer 1234\n"
	    "17  042776 012574 MOVE D-PDL LOCAL|1274\n"
	    "21  014777 177776 BR 21\n"
	    "23  174003        BR-ILL-7 ; invalid\n"
	    "24  000000        (none) ; undefined\n"
	    "25  034005        BR-NIL 33 ; target outside the code\n"
	    "26  042020        MOVE D-PDL FEF|20 ; FEF|20 is outside the FEF\n") == 0);
}

LM_TEST(fef_disassemble_marks_a_truncated_last_instruction)
{
	image_t im = sample();
	lm_fef_t fef;
	listing_t l = {0};

	im.words[11] = halves(MOVE_PDL_EXT, 0);
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_disassemble(&fef, NULL, collect, &l) == LM_FEF_ETRUNCATED);
	LM_CHECK(l.lines == 7);
	LM_CHECK(strstr(l.text, "\n26  042776 ; truncated\n") != NULL);
}

LM_TEST(fef_disassemble_stops_on_request_and_on_read_failure)
{
	image_t im = sample();
	lm_fef_t fef;
	listing_t l = {.stop_after = 2};

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_disassemble(&fef, NULL, collect, &l) == LM_FEF_ESTOPPED);
	LM_CHECK(l.lines == 2);

	l = (listing_t){0};
	im.fails = true;
	im.fail = 01000 + 9;
	LM_CHECK(lm_fef_disassemble(&fef, NULL, collect, &l) == LM_FEF_EREAD);
	LM_CHECK(l.lines == 2);

	/* An unreadable operand word is annotated, not fatal. */
	l = (listing_t){0};
	im.fail = 01000 + LM_FEFHI_FCTN_NAME;
	LM_CHECK(lm_fef_disassemble(&fef, NULL, collect, &l) == LM_FEF_OK);
	LM_CHECK(strstr(l.text, "FEF|2 is unreadable\n") != NULL);
}

LM_TEST(fef_format_line_truncates_within_the_buffer)
{
	image_t im = sample();
	const char *full = "16  042002        MOVE D-PDL FEF|2 ; FEF|2 %FEFHI-FCTN-NAME: dtp 3 pointer 1234";
	char buf[96];
	lm_fef_t fef;
	size_t len, size;
	uint32_t next;

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_format_line(&fef, 14, NULL, NULL, 0, &len, &next) == LM_FEF_OK);
	LM_CHECK(len == strlen(full) && next == 15);
	for (size = 1; size <= sizeof(buf); size++) {
		memset(buf, 'X', sizeof(buf));
		LM_CHECK(lm_fef_format_line(&fef, 14, NULL, buf, size, &len, &next) == LM_FEF_OK);
		LM_CHECK(len == strlen(full));
		LM_CHECK(strlen(buf) == (size - 1 < len ? size - 1 : len));
		LM_CHECK(strncmp(buf, full, strlen(buf)) == 0);
		if (size < sizeof(buf))
			LM_CHECK(buf[size] == 'X');
	}
	LM_CHECK(lm_fef_format_line(&fef, 13, NULL, buf, sizeof(buf), &len, &next) == LM_FEF_EPC);
	LM_CHECK(len == 0 && buf[0] == '\0');
}

/* A namer that gives every word the same name, `count` characters of `text` (count may exceed size). */
typedef struct fixed_name {
	const char *text;
	size_t count;
	lm_q_t seen;
} fixed_name_t;

static size_t name_fixed(void *ctx, lm_q_t word, char *name, size_t size)
{
	fixed_name_t *f = ctx;
	size_t n = strlen(f->text);

	LM_CHECK(size == LM_FEF_NAME_MAX);
	memcpy(name, f->text, n < size ? n : size);
	f->seen = word;
	return f->count;
}

LM_TEST(fef_format_line_names_an_operand_through_the_namer)
{
	image_t im = sample();
	char buf[LM_FEF_LINE_MAX], longest[LM_FEF_NAME_MAX + 1];
	fixed_name_t f = {.text = "PRINT-NAME", .count = 10};
	lm_fef_namer_t namer = {name_fixed, &f};
	lm_fef_t fef;
	size_t len;
	uint32_t next;

	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_format_line(&fef, 14, &namer, buf, sizeof(buf), &len, &next) == LM_FEF_OK);
	LM_CHECK(strcmp(buf, "16  042002        MOVE D-PDL FEF|2 ; FEF|2 %FEFHI-FCTN-NAME: PRINT-NAME") == 0);
	LM_CHECK(len == strlen(buf) && next == 15);
	LM_CHECK(f.seen == im.words[LM_FEFHI_FCTN_NAME]); /* the namer is given the operand's word */

	/* A name of LM_FEF_NAME_MAX characters is printed whole. */
	memset(longest, 'N', LM_FEF_NAME_MAX);
	longest[LM_FEF_NAME_MAX] = '\0';
	f = (fixed_name_t){.text = longest, .count = LM_FEF_NAME_MAX};
	LM_CHECK(lm_fef_format_line(&fef, 14, &namer, buf, sizeof(buf), &len, &next) == LM_FEF_OK);
	LM_CHECK(len < LM_FEF_LINE_MAX && strstr(buf, longest) != NULL && strlen(strstr(buf, longest)) == LM_FEF_NAME_MAX);

	/* No name, or a count past the buffer, keeps the slot form. */
	f.count = LM_FEF_NAME_MAX + 1;
	LM_CHECK(lm_fef_format_line(&fef, 14, &namer, buf, sizeof(buf), &len, &next) == LM_FEF_OK);
	LM_CHECK(strcmp(buf, "16  042002        MOVE D-PDL FEF|2 ; FEF|2 %FEFHI-FCTN-NAME: dtp 3 pointer 1234") == 0);
	f.count = 0;
	LM_CHECK(lm_fef_format_line(&fef, 14, &namer, buf, sizeof(buf), &len, &next) == LM_FEF_OK);
	LM_CHECK(strcmp(buf, "16  042002        MOVE D-PDL FEF|2 ; FEF|2 %FEFHI-FCTN-NAME: dtp 3 pointer 1234") == 0);
}

LM_TEST(fef_format_line_without_a_namer_reads_only_the_fef)
{
	image_t im = sample();
	listing_t with_null = {0}, with_none = {0};
	fixed_name_t f = {.text = "", .count = 0};
	lm_fef_namer_t none = {name_fixed, &f};
	lm_fef_t fef;

	/* NULL and a namer that names nothing print the same text, byte for byte. */
	LM_CHECK(lm_fef_open(reader(&im), 01000, &fef) == LM_FEF_OK);
	LM_CHECK(lm_fef_disassemble(&fef, NULL, collect, &with_null) == LM_FEF_OK);
	LM_CHECK(lm_fef_disassemble(&fef, &none, collect, &with_none) == LM_FEF_OK);
	LM_CHECK(with_null.len == with_none.len && memcmp(with_null.text, with_none.text, with_null.len + 1) == 0);
	LM_CHECK(strstr(with_null.text, "FEF|2 %FEFHI-FCTN-NAME: dtp 3 pointer 1234\n") != NULL);
}

LM_TEST(fef_strerror_names_every_error)
{
	unsigned e;

	for (e = 0; e < LM_FEF_ERROR_COUNT; e++)
		LM_CHECK(strcmp(lm_fef_strerror((lm_fef_error_t)e), "unknown error") != 0);
	LM_CHECK(strcmp(lm_fef_strerror(LM_FEF_ERROR_COUNT), "unknown error") == 0);
}
