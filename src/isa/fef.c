/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The FEF reader and disassembler (include/lm/fef.h). Every fact about the
 * layout comes from include/lm/fef_layout.h, which tools/gen-fef-layout
 * generates from profiles/100/strata/fef.dl and refuses to write when the
 * table's start PC, fetch or limit rule differs from the one implemented
 * here. Every address and PC computation is checked before it is made:
 * the FEF lies inside the virtual address space, so word addr + i for
 * i < length never overflows, and PCs stay below 2 * length.
 */

#include "lm/fef.h"
#include "lm/fef_layout.h"
#include "out.h"

/* The header words lm_fef_open reads are fixed header words. */
_Static_assert(LM_FEF_START_PC_WORD < LM_FEF_HEADER_LENGTH &&
    LM_FEF_LENGTH_WORD < LM_FEF_HEADER_LENGTH &&
    LM_FEFHI_FCTN_NAME < LM_FEF_HEADER_LENGTH &&
    LM_FEF_FAST_ARG_WORD < LM_FEF_HEADER_LENGTH &&
    LM_FEF_ADL_WORD < LM_FEF_HEADER_LENGTH &&
    LM_FEFHI_MISC < LM_FEF_HEADER_LENGTH,
    "a header fact is read from outside the fixed header");

/* The flags, and the start PC when LM_FEF_START_PC_WORD is the header
 * word (as in profile 100), lie in the header word's rest field. */
_Static_assert(((LM_FEF_START_PC_MASK | LM_FEFH_NO_ADL_MASK |
    LM_FEFH_FAST_ARG_MASK | LM_FEFH_SV_BIND_MASK |
    LM_FEFH_GET_SELF_MAPPING_TABLE_MASK) & ~LM_HEADER_REST_FIELD_MASK) == 0,
    "a FEF header field overlaps the header type");

/* An ADL entry's syntax and init option index 32-bit code sets. */
_Static_assert(LM_FEF_ARG_SYNTAX_SIZE <= 5 && LM_FEF_INIT_OPTION_SIZE <= 5,
    "an ADL code is too wide for its code set");

/* A start PC fits in uint32_t arithmetic with any length. */
_Static_assert(LM_FEF_START_PC_MASK <= 0xffffu, "the start PC is wider than 16 bits");

/* The fields lm_fef_t holds fit its members; the ADL's sum fits too. */
_Static_assert(LM_ARG_DESC_MIN_ARGS_SIZE <= 8 && LM_ARG_DESC_MAX_ARGS_SIZE <= 8 &&
    LM_FEFHI_MS_LOCAL_BLOCK_LENGTH_SIZE <= 8 &&
    LM_FEFHI_MS_ARG_DESC_ORG_SIZE <= 15 && LM_FEFHI_MS_BIND_DESC_LENGTH_SIZE <= 15,
    "a header field is wider than the lm_fef_t member that holds it");

static int read_word(const lm_word_reader_t *reader, uint32_t vaddr, lm_q_t *out)
{
	return reader->read(reader->ctx, vaddr, out);
}

/*
 * The header type: FEF, a fast-FEF type (unused in System 100, fef.dl
 * fef_fast_fef: the microcode stops on one), or anything else.
 */
static lm_fef_error_t check_header_type(lm_q_t header)
{
	if (lm_q_data_type(header) != LM_DTP_HEADER)
		return LM_FEF_EDATA_TYPE;
	switch (LM_FIELD_GET(header, HEADER_TYPE_FIELD)) {
	case LM_HEADER_TYPE_FEF:
		return LM_FEF_OK;
	case LM_HEADER_TYPE_FAST_FEF_FIXED_ARGS_NO_LOCALS:
	case LM_HEADER_TYPE_FAST_FEF_VAR_ARGS_NO_LOCALS:
	case LM_HEADER_TYPE_FAST_FEF_FIXED_ARGS_WITH_LOCALS:
	case LM_HEADER_TYPE_FAST_FEF_VAR_ARGS_WITH_LOCALS:
		return LM_FEF_EFAST_FEF;
	default:
		return LM_FEF_EHEADER_TYPE;
	}
}

/*
 * The limit PC (fef.dl fef_limit_pc): twice the length, less one when the
 * halfword before that, the odd half of the last word, is zero.
 */
static uint32_t limit_pc(uint32_t length, lm_q_t last)
{
	uint32_t limit = 2 * length;

	if (((last >> LM_FEF_ODD_PC_POS) & 0xffffu) == 0)
		limit--;
	return limit;
}

/* Whether an init word follows the ADL entry (fef.dl fef_adl_entry_words). */
static bool adl_has_init(lm_q_t entry)
{
	uint32_t syntax = LM_FIELD_GET(entry, FEF_ARG_SYNTAX);
	uint32_t option = LM_FIELD_GET(entry, FEF_INIT_OPTION);

	return ((LM_FEF_ADL_INIT_SYNTAXES >> syntax) & 1u) != 0 &&
	    ((LM_FEF_ADL_INIT_OPTIONS >> option) & 1u) != 0;
}

/* Reads ADL word `*at`, which must lie before `code`, and steps past it. */
static lm_fef_error_t adl_word(const lm_fef_t *f, uint32_t code, uint32_t *at,
    lm_q_t *out)
{
	if (*at >= code)
		return LM_FEF_EADL_END;
	if (read_word(&f->reader, f->addr + *at, out) != 0)
		return LM_FEF_EREAD;
	(*at)++;
	return LM_FEF_OK;
}

/*
 * The ADL walk (fef.dl fef_adl_location, fef_adl_entry_words): from the origin,
 * length entries, each one word, then a name word and an init word when
 * the entry calls for them, every word before the word that holds the
 * start PC. That word lies inside the FEF, so f->addr + at never
 * overflows. Stores the index one past the last word in *end.
 */
static lm_fef_error_t walk_adl(const lm_fef_t *f, lm_fef_adl_t visit,
    void *ctx, uint32_t *end)
{
	uint32_t at = f->adl_origin, code = f->start_pc / 2;
	lm_fef_adl_entry_t e;
	lm_fef_error_t error;

	for (uint32_t n = 0; n < f->adl_length; n++) {
		e = (lm_fef_adl_entry_t){.number = n, .index = at};
		if ((error = adl_word(f, code, &at, &e.entry)) != LM_FEF_OK)
			return error;
		e.has_name = LM_FIELD_GET(e.entry, FEF_NAME_PRESENT) ==
		    LM_FEF_ADL_NAME_PRESENT_CODE;
		if (e.has_name && (error = adl_word(f, code, &at, &e.name)) != LM_FEF_OK)
			return error;
		e.has_init = adl_has_init(e.entry);
		if (e.has_init && (error = adl_word(f, code, &at, &e.init)) != LM_FEF_OK)
			return error;
		if (visit != NULL && visit(ctx, &e) != 0)
			return LM_FEF_ESTOPPED;
	}
	*end = at;
	return LM_FEF_OK;
}

lm_fef_error_t lm_fef_open_code(lm_word_reader_t reader, uint32_t addr,
    lm_fef_t *fef)
{
	lm_fef_t f = {.reader = reader, .addr = addr};
	lm_q_t length_word, last, word;
	lm_fef_error_t error;

	if (addr > LM_Q_POINTER_MASK)
		return LM_FEF_EADDRESS;
	if (read_word(&reader, addr, &f.header) != 0)
		return LM_FEF_EREAD;
	error = check_header_type(f.header);
	if (error != LM_FEF_OK)
		return error;

	/* The fixed header and one word of code must fit before reading. */
	if (LM_Q_POINTER_MASK - addr < LM_FEF_HEADER_LENGTH)
		return LM_FEF_EEXTENT;
	if (read_word(&reader, addr + LM_FEF_LENGTH_WORD, &length_word) != 0)
		return LM_FEF_EREAD;
	f.length = LM_FIELD_GET(length_word, FEF_LENGTH);
	if (f.length <= LM_FEF_HEADER_LENGTH)
		return LM_FEF_ESHORT;
	if (f.length - 1 > LM_Q_POINTER_MASK - addr)
		return LM_FEF_EEXTENT;

	if (read_word(&reader, addr + f.length - 1, &last) != 0)
		return LM_FEF_EREAD;
	f.limit_pc = limit_pc(f.length, last);
	if (read_word(&reader, addr + LM_FEF_START_PC_WORD, &word) != 0)
		return LM_FEF_EREAD;
	f.start_pc = LM_FIELD_GET(word, FEF_START_PC);
	if (f.start_pc < 2u * LM_FEF_HEADER_LENGTH || f.start_pc >= f.limit_pc)
		return LM_FEF_ESTART_PC;
	*fef = f;
	return LM_FEF_OK;
}

lm_fef_error_t lm_fef_open(lm_word_reader_t reader, uint32_t addr, lm_fef_t *fef)
{
	lm_fef_t f;
	lm_q_t word;
	lm_fef_error_t error = lm_fef_open_code(reader, addr, &f);

	if (error != LM_FEF_OK)
		return error;
	f.no_adl = LM_FIELD_GET(f.header, FEFH_NO_ADL) != 0;
	f.fast_arg = LM_FIELD_GET(f.header, FEFH_FAST_ARG) != 0;
	f.specials_bound = LM_FIELD_GET(f.header, FEFH_SV_BIND) != 0;
	f.self_mapping = LM_FIELD_GET(f.header, FEFH_GET_SELF_MAPPING_TABLE) != 0;

	if (read_word(&reader, addr + LM_FEFHI_FCTN_NAME, &f.name) != 0)
		return LM_FEF_EREAD;
	if (f.fast_arg) {
		if (read_word(&reader, addr + LM_FEF_FAST_ARG_WORD, &word) != 0)
			return LM_FEF_EREAD;
		f.fast_min_args = (uint8_t)LM_FIELD_GET(word, ARG_DESC_MIN_ARGS);
		f.fast_max_args = (uint8_t)LM_FIELD_GET(word, ARG_DESC_MAX_ARGS);
	}
	if (read_word(&reader, addr + LM_FEFHI_MISC, &word) != 0)
		return LM_FEF_EREAD;
	f.local_block_length = (uint8_t)LM_FIELD_GET(word, FEFHI_MS_LOCAL_BLOCK_LENGTH);
	if (!f.no_adl || !f.fast_arg) {
		if (read_word(&reader, addr + LM_FEF_ADL_WORD, &word) != 0)
			return LM_FEF_EREAD;
		f.adl_origin = (uint16_t)LM_FIELD_GET(word, FEFHI_MS_ARG_DESC_ORG);
		f.adl_length = (uint16_t)LM_FIELD_GET(word, FEFHI_MS_BIND_DESC_LENGTH);
		f.adl_end = f.adl_origin;
		if (f.adl_length != 0 && f.adl_origin < LM_FEF_HEADER_LENGTH)
			return LM_FEF_EADL_ORIGIN;
		error = walk_adl(&f, NULL, NULL, &f.adl_end);
		if (error != LM_FEF_OK)
			return error;
		f.adl_read = true;
		f.unverified = LM_FEF_ADL_BOUNDS_UNVERIFIED != 0;
	}
	*fef = f;
	return LM_FEF_OK;
}

lm_fef_error_t lm_fef_walk_adl(const lm_fef_t *fef, lm_fef_adl_t visit, void *ctx)
{
	uint32_t end;

	return walk_adl(fef, visit, ctx, &end);
}

lm_fef_error_t lm_fef_word(const lm_fef_t *fef, uint32_t index, lm_q_t *out)
{
	if (index >= fef->length)
		return LM_FEF_EINDEX;
	if (read_word(&fef->reader, fef->addr + index, out) != 0)
		return LM_FEF_EREAD;
	return LM_FEF_OK;
}

lm_fef_error_t lm_fef_fetch(const lm_fef_t *fef, uint32_t pc, uint16_t *out)
{
	lm_q_t word;

	if (pc < fef->start_pc || pc >= fef->limit_pc)
		return LM_FEF_EPC;
	if (read_word(&fef->reader, fef->addr + pc / 2, &word) != 0)
		return LM_FEF_EREAD;
	*out = (uint16_t)(word >> ((pc & 1u) != 0 ? LM_FEF_ODD_PC_POS : LM_FEF_EVEN_PC_POS));
	return LM_FEF_OK;
}

lm_fef_error_t lm_fef_insn(const lm_fef_t *fef, uint32_t pc, lm_op_t *op)
{
	uint16_t word, next = 0;
	lm_fef_error_t error;

	error = lm_fef_fetch(fef, pc, &word);
	if (error != LM_FEF_OK)
		return error;
	if (lm_insn_length(word) == 2) {
		if (pc + 1 >= fef->limit_pc) {
			*op = lm_decode(word, 0);
			return LM_FEF_ETRUNCATED;
		}
		error = lm_fef_fetch(fef, pc + 1, &next);
		if (error != LM_FEF_OK)
			return error;
	}
	*op = lm_decode(word, next);
	return LM_FEF_OK;
}

/*
 * The word a FEF operand addresses, after " ; FEF|index": the name `namer`
 * gives it when there is one, else its data type and pointer.
 */
static void put_fef_operand(lm_out_t *out, const lm_fef_t *fef,
    const lm_fef_namer_t *namer, uint32_t index)
{
	char name[LM_FEF_NAME_MAX];
	size_t named = 0;
	lm_q_t word;

	put_str(out, " ; FEF|");
	put_octal(out, index, 1);
	switch (lm_fef_word(fef, index, &word)) {
	case LM_FEF_OK:
		if (index < LM_FEF_HEADER_LENGTH) {
			put_char(out, ' ');
			put_str(out, lm_fef_header_word_names[index]);
		}
		if (namer != NULL)
			named = namer->name(namer->ctx, word, name, sizeof(name));
		put_str(out, ": ");
		if (named > 0 && named <= sizeof(name)) {
			for (size_t i = 0; i < named; i++)
				put_char(out, name[i]);
		} else {
			put_str(out, "dtp ");
			put_octal(out, lm_q_data_type(word), 1);
			put_str(out, " pointer ");
			put_octal(out, lm_q_pointer(word), 1);
		}
		break;
	case LM_FEF_EINDEX:
		put_str(out, " is outside the FEF");
		break;
	default:
		put_str(out, " is unreadable");
		break;
	}
}

lm_fef_error_t lm_fef_format_line(const lm_fef_t *fef, uint32_t pc,
    const lm_fef_namer_t *namer, char *buf, size_t size, size_t *len,
    uint32_t *next)
{
	lm_out_t out = {buf, size, 0};
	char insn[LM_FEF_LINE_MAX];
	lm_op_t op;
	lm_fef_error_t error;
	int64_t target;

	*len = 0;
	error = lm_fef_insn(fef, pc, &op);
	if (error != LM_FEF_OK && error != LM_FEF_ETRUNCATED) {
		put_end(&out);
		return error;
	}

	put_octal(&out, pc, 1);
	put_str(&out, "  ");
	if (error == LM_FEF_ETRUNCATED) {
		put_octal(&out, op.raw, 6);
		put_str(&out, " ; truncated");
		*next = fef->limit_pc;
	} else {
		lm_insn_format(insn, sizeof(insn), &op, pc);
		put_str(&out, insn);
		if (op.mode == LM_AMODE_FEF)
			put_fef_operand(&out, fef, namer, op.index);
		target = (int64_t)pc + op.branch_target;
		if (op.form == LM_FORM_BRANCH && op.status != LM_OP_INVALID &&
		    (target < fef->start_pc || target >= fef->limit_pc))
			put_str(&out, " ; target outside the code");
		*next = pc + op.len;
	}
	put_end(&out);
	*len = out.len;
	return error;
}

lm_fef_error_t lm_fef_disassemble(const lm_fef_t *fef,
    const lm_fef_namer_t *namer, lm_fef_line_t emit, void *ctx)
{
	char line[LM_FEF_LINE_MAX];
	uint32_t pc = fef->start_pc, next;
	size_t len;
	lm_fef_error_t error;

	while (pc < fef->limit_pc) {
		error = lm_fef_format_line(fef, pc, namer, line, sizeof(line), &len, &next);
		if (error != LM_FEF_OK && error != LM_FEF_ETRUNCATED)
			return error;
		if (emit(ctx, pc, next, line) != 0)
			return LM_FEF_ESTOPPED;
		if (error != LM_FEF_OK)
			return error;
		pc = next;
	}
	return LM_FEF_OK;
}

const char *lm_fef_strerror(lm_fef_error_t error)
{
	static const char *const text[LM_FEF_ERROR_COUNT] = {
		[LM_FEF_OK] = "no error",
		[LM_FEF_EREAD] = "a word of the FEF could not be read",
		[LM_FEF_EADDRESS] = "the address is not a virtual address",
		[LM_FEF_EDATA_TYPE] = "the first word is not a header",
		[LM_FEF_EHEADER_TYPE] = "the header is not a FEF header",
		[LM_FEF_EFAST_FEF] = "a fast-FEF header type, which System 100 does not use",
		[LM_FEF_ESHORT] = "the length leaves no word after the fixed header",
		[LM_FEF_EEXTENT] = "the FEF runs past the last virtual address",
		[LM_FEF_ESTART_PC] = "the start PC is in the fixed header or not below the limit PC",
		[LM_FEF_EADL_ORIGIN] = "the ADL starts in the fixed header",
		[LM_FEF_EADL_END] = "the ADL runs into the code",
		[LM_FEF_EPC] = "the PC is outside the code",
		[LM_FEF_EINDEX] = "the word index is outside the FEF",
		[LM_FEF_ETRUNCATED] = "the last instruction's second halfword is past the code",
		[LM_FEF_ESTOPPED] = "the walk was stopped",
	};

	if ((unsigned)error >= LM_FEF_ERROR_COUNT)
		return "unknown error";
	return text[error];
}
