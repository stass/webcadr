/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The macroinstruction decoder and its one-line printer (include/lm/decode.h).
 *
 * The decode follows the guest disassembler. Its fields (REG, DISP) come
 * from the instruction, or for a two-halfword instruction other than a
 * branch from the second halfword (the extended address). The generated
 * table lm_isa_forms gives each wide opcode its form, one per clause of
 * the disassembler's operations table; each form is decoded below from
 * the generated names and rules. tools/gen-decode-tables refuses tables
 * of any other shape, and the static assertions below tie each table's
 * size to the field that indexes it. The microcode's dispatch decides
 * INVALID: the generator checks that it traps exactly the opcodes with no
 * form.
 */

#include "lm/decode.h"

/* Row types of the generated tables. */
typedef struct lm_isa_piece {
	uint8_t pos, bits, at;    /* second-halfword field placed at bit `at` */
} lm_isa_piece_t;

typedef struct lm_isa_nd4 {
	const char *name;         /* NULL: the sub-opcode is undefined */
	bool        address;
} lm_isa_nd4_t;

typedef struct lm_isa_range {
	uint16_t    from, below;  /* misc numbers from <= n < below */
	uint16_t    minus;        /* count = n - minus */
	const char *name;
} lm_isa_range_t;

typedef struct lm_isa_selected {
	uint16_t    number;       /* misc number whose destination field */
	const char *names[4];     /* selects one of these operations */
} lm_isa_selected_t;

typedef struct lm_isa_mode_run {
	uint8_t  reg_from, reg_to;
	uint16_t off_from, off_to;
	uint8_t  mode;            /* lm_amode_t */
	bool     whole;           /* index the whole displacement, not the offset */
	uint16_t minus;           /* index = (displacement or offset) - minus;
	                             the generator keeps minus <= off_from */
	bool     unverified;
} lm_isa_mode_run_t;

#include "decode_tables.h"

#define LM_NELEM(a) (sizeof(a) / sizeof((a)[0]))
#define LM_FIELD_VALUES(bits) (1u << (bits))

/* Every table indexed by a field has one entry per value of the field. */
_Static_assert(LM_NELEM(lm_isa_forms) == LM_FIELD_VALUES(LM_ISA_OP_WIDE_BITS),
    "one form per wide opcode");
_Static_assert(LM_NELEM(lm_isa_main_names) == LM_ISA_WIDEN_BELOW,
    "one main name per opcode below the widening bound");
_Static_assert(LM_NELEM(lm_isa_dest_names) == LM_FIELD_VALUES(LM_ISA_DEST_BITS),
    "one name per destination");
_Static_assert(LM_NELEM(lm_isa_misc_selected[0].names) ==
    LM_FIELD_VALUES(LM_ISA_DEST_BITS), "one selected name per destination");
_Static_assert(LM_NELEM(lm_isa_nd_names) == LM_FORM_ND3 - LM_FORM_ND1 + 1,
    "one name row per ND form");
_Static_assert(LM_NELEM(lm_isa_nd_names[0]) == LM_FIELD_VALUES(LM_ISA_SUBOP_BITS),
    "one ND name per sub-opcode");
_Static_assert(LM_NELEM(lm_isa_branch_names) == LM_FIELD_VALUES(LM_ISA_SUBOP_BITS),
    "one branch name per sub-opcode");
_Static_assert(LM_NELEM(lm_isa_nd4) == LM_FIELD_VALUES(LM_ISA_SUBOP_BITS),
    "one ND4 entry per sub-opcode");
_Static_assert(LM_NELEM(lm_isa_arefi_names) == LM_FIELD_VALUES(LM_ISA_REG_BITS) &&
    LM_ISA_EXT_REG_BITS == LM_ISA_REG_BITS, "one AREFI name per register");
_Static_assert(LM_NELEM(lm_isa_misc_array_names) ==
    LM_FIELD_VALUES(LM_ISA_MISC_ARRAY_NAME_BITS), "one array name per value");
_Static_assert(LM_ISA_EXTENDED_OFFSET_BITS <= 16, "extended offset fits");

static unsigned field(unsigned word, unsigned pos, unsigned bits)
{
	return (word >> pos) & (LM_FIELD_VALUES(bits) - 1u);
}

unsigned lm_insn_length(uint16_t word)
{
	unsigned narrow = field(word, LM_ISA_OP_POS, LM_ISA_OP_BITS);
	unsigned disp = field(word, LM_ISA_DISP_POS, LM_ISA_DISP_BITS);

	if (narrow == LM_ISA_LONG_BRANCH_OP && disp == LM_ISA_LONG_BRANCH_DISP)
		return 2;
	if (narrow < LM_ISA_EXTENDED_BELOW && disp == LM_ISA_EXTENDED_DISP)
		return 2;
	return 1;
}

const char *lm_amode_name(lm_amode_t mode)
{
	return (unsigned)mode < LM_NELEM(lm_isa_mode_names) ?
	    lm_isa_mode_names[mode] : NULL;
}

const lm_misc_info_t *lm_misc_info(unsigned number)
{
	const lm_misc_info_t *info;

	if (number < LM_ISA_MISC_FIRST || number > LM_ISA_MISC_LAST)
		return NULL;
	info = &lm_isa_misc[number - LM_ISA_MISC_FIRST];
	return info->name != NULL ? info : NULL;
}

/* The second halfword's register field and assembled offset. */
static unsigned extended_offset(uint16_t ext)
{
	unsigned offset = 0;
	size_t i;

	for (i = 0; i < LM_NELEM(lm_isa_extended_offset); i++) {
		const lm_isa_piece_t *p = &lm_isa_extended_offset[i];
		offset |= field(ext, p->pos, p->bits) << p->at;
	}
	return offset;
}

/*
 * The source address mode of op->reg and `disp`: a one-word address splits
 * the displacement into the register and an offset; an extended one has
 * the second halfword's offset as its displacement.
 */
static void decode_address(lm_op_t *op, unsigned disp, bool extended)
{
	const lm_isa_mode_run_t *runs = extended ?
	    lm_isa_modes_extended : lm_isa_modes_one_word;
	size_t nruns = extended ?
	    LM_NELEM(lm_isa_modes_extended) : LM_NELEM(lm_isa_modes_one_word);
	size_t i;

	op->offset = (uint16_t)(extended ? disp :
	    field(disp, 0, LM_ISA_REG_POS - LM_ISA_DISP_POS));
	/* The generator checked that the runs cover every register and offset. */
	for (i = 0; i < nruns; i++) {
		const lm_isa_mode_run_t *run = &runs[i];
		if (op->reg < run->reg_from || op->reg > run->reg_to ||
		    op->offset < run->off_from || op->offset > run->off_to)
			continue;
		op->mode = run->mode;
		op->index = (uint16_t)((run->whole ? disp : op->offset) - run->minus);
		op->unverified |= run->unverified;
		if (run->mode == LM_AMODE_UNDEFINED)
			op->status = LM_OP_UNDEFINED;
		return;
	}
	op->mode = LM_AMODE_UNDEFINED;
	op->status = LM_OP_UNDEFINED;
}

static void decode_branch(lm_op_t *op, unsigned disp)
{
	int32_t d;

	op->name = lm_isa_branch_names[op->sub];
	if ((LM_ISA_ILLOP_BRANCHES >> op->sub) & 1u) {
		op->status = LM_OP_INVALID;
		return;
	}
	if (op->len == 2) {
		d = op->ext >= LM_ISA_LONG_NEGATIVE_FROM ?
		    (int32_t)op->ext - 65536 : (int32_t)op->ext;
		op->branch_disp = d;
		op->branch_target = LM_ISA_LONG_PC_ADVANCE + d + LM_ISA_LONG_ADDEND;
		op->unverified |= LM_ISA_LONG_UNVERIFIED;
		return;
	}
	d = disp >= LM_ISA_BRANCH_NEGATIVE_FROM ?
	    (int32_t)disp - (int32_t)LM_FIELD_VALUES(LM_ISA_DISP_BITS) : (int32_t)disp;
	op->branch_disp = d;
	op->branch_target = LM_ISA_SHORT_PC_ADVANCE + d + LM_ISA_SHORT_ADDEND;
	if (disp >= LM_ISA_BRANCH_UNVERIFIED_FROM &&
	    disp < LM_ISA_BRANCH_UNVERIFIED_BELOW)
		op->unverified = true;
}

/* A misc number below the array bound: an array reference and its index. */
static void decode_misc_array(lm_op_t *op, unsigned n)
{
	op->name = lm_isa_misc_array_names[field(n,
	    LM_ISA_MISC_ARRAY_NAME_POS, LM_ISA_MISC_ARRAY_NAME_BITS)];
	op->operand = (uint16_t)field(n, LM_ISA_MISC_ARRAY_INDEX_POS,
	    LM_ISA_MISC_ARRAY_INDEX_BITS);
	if (field(n, LM_ISA_MISC_ARRAY_TEST_POS, LM_ISA_MISC_ARRAY_TEST_BITS) ==
	    LM_ISA_MISC_ARRAY_TEST_VALUE)
		op->operand += LM_ISA_MISC_ARRAY_ADD;
	op->has_operand = true;
}

/*
 * The misc number is the displacement plus the extension when the sub-
 * opcode's extension bit is set. The cases, in the disassembler's order:
 * array references, the counted ranges (UNBIND, PDL-POP), the numbers
 * whose destination field selects the operation, then the misc table.
 */
static void decode_misc(lm_op_t *op, unsigned disp)
{
	const lm_misc_info_t *info;
	unsigned n = disp;
	size_t i;

	if (op->sub & LM_ISA_MISC_EXT_SUBOP_MASK)
		n += LM_ISA_MISC_EXTENSION;
	op->misc = (uint16_t)n;
	if (n < LM_ISA_MISC_ARRAY_BELOW) {
		decode_misc_array(op, n);
		return;
	}
	for (i = 0; i < LM_NELEM(lm_isa_misc_ranges); i++) {
		const lm_isa_range_t *r = &lm_isa_misc_ranges[i];
		if (n >= r->from && n < r->below) {
			op->name = r->name;
			op->operand = (uint16_t)(n - r->minus);
			op->has_operand = true;
			return;
		}
	}
	info = lm_misc_info(n);
	if (info != NULL)
		op->unverified |= info->unverified;
	for (i = 0; i < LM_NELEM(lm_isa_misc_selected); i++) {
		if (n == lm_isa_misc_selected[i].number) {
			op->name = lm_isa_misc_selected[i].names[op->dest];
			op->dest_selects = true;
			return;
		}
	}
	if (info == NULL)
		op->status = LM_OP_UNDEFINED;
	else
		op->name = info->name;
}

static void decode_arefi(lm_op_t *op, unsigned disp)
{
	op->sub = op->reg;
	op->name = lm_isa_arefi_names[op->sub];
	op->operand = (uint16_t)field(disp, LM_ISA_AREFI_INDEX_POS,
	    LM_ISA_AREFI_INDEX_BITS);
	if ((LM_ISA_AREFI_ADD_REGISTERS >> op->sub) & 1u)
		op->operand += LM_ISA_AREFI_ADD;
	op->has_operand = true;
}

lm_op_t lm_decode(uint16_t word, uint16_t next)
{
	lm_op_t op = {0};
	unsigned disp, sub;
	bool extended;

	op.raw = word;
	op.len = (uint8_t)lm_insn_length(word);
	op.ext = op.len == 2 ? next : 0;
	op.status = LM_OP_LEGAL;
	op.mode = LM_AMODE_NONE;
	op.opcode = (uint8_t)field(word, LM_ISA_OP_WIDE_POS, LM_ISA_OP_WIDE_BITS);
	op.form = word == 0 ? LM_FORM_ZERO : lm_isa_forms[op.opcode];
	op.dest = (uint8_t)field(word, LM_ISA_DEST_POS, LM_ISA_DEST_BITS);
	sub = field(word, LM_ISA_SUBOP_POS, LM_ISA_SUBOP_BITS);

	/* REG and DISP: from the second halfword for an extended address. */
	extended = op.len == 2 && op.form != LM_FORM_BRANCH;
	if (extended) {
		op.reg = (uint8_t)field(op.ext, LM_ISA_EXT_REG_POS, LM_ISA_EXT_REG_BITS);
		disp = extended_offset(op.ext);
	} else {
		op.reg = (uint8_t)field(word, LM_ISA_REG_POS, LM_ISA_REG_BITS);
		disp = field(word, LM_ISA_DISP_POS, LM_ISA_DISP_BITS);
	}

	switch (op.form) {
	case LM_FORM_ZERO:
		op.status = LM_OP_UNDEFINED;
		break;
	case LM_FORM_MAIN:
		op.name = lm_isa_main_names[op.opcode];
		decode_address(&op, disp, extended);
		break;
	case LM_FORM_ND1:
	case LM_FORM_ND2:
	case LM_FORM_ND3:
		op.sub = (uint8_t)sub;
		op.name = lm_isa_nd_names[op.form - LM_FORM_ND1][sub];
		decode_address(&op, disp, extended);
		break;
	case LM_FORM_BRANCH:
		op.sub = (uint8_t)sub;
		decode_branch(&op, disp);
		break;
	case LM_FORM_MISC:
		op.sub = (uint8_t)sub;
		decode_misc(&op, disp);
		break;
	case LM_FORM_ND4:
		op.sub = (uint8_t)sub;
		op.name = lm_isa_nd4[sub].name;
		if (op.name == NULL)
			op.status = LM_OP_UNDEFINED;
		else if (lm_isa_nd4[sub].address)
			decode_address(&op, disp, extended);
		break;
	case LM_FORM_AREFI:
		decode_arefi(&op, disp);
		break;
	default:
		op.form = LM_FORM_NONE;
		op.status = ((LM_ISA_TRAP_OPCODES >> op.opcode) & 1u) ?
		    LM_OP_INVALID : LM_OP_UNDEFINED;
		break;
	}
	return op;
}

/* The printer: a bounded writer that counts what it could not store. */

typedef struct lm_out {
	char  *buf;
	size_t size, len;
} lm_out_t;

static void put_char(lm_out_t *out, char c)
{
	if (out->len + 1 < out->size)
		out->buf[out->len] = c;
	out->len++;
}

static void put_str(lm_out_t *out, const char *s)
{
	while (*s != '\0')
		put_char(out, *s++);
}

static void put_octal(lm_out_t *out, int64_t value, unsigned min_digits)
{
	char digits[24];
	unsigned n = 0;
	uint64_t v;

	if (value < 0)
		put_char(out, '-');
	v = value < 0 ? (uint64_t)0 - (uint64_t)value : (uint64_t)value;
	do {
		digits[n++] = (char)('0' + (v & 7u));
		v >>= 3;
	} while (v != 0);
	while (n < min_digits && n < sizeof(digits))
		digits[n++] = '0';
	while (n > 0)
		put_char(out, digits[--n]);
}

static void put_word(lm_out_t *out, const char *s)
{
	put_char(out, ' ');
	put_str(out, s != NULL ? s : "(none)");
}

static void put_number(lm_out_t *out, int64_t value)
{
	put_char(out, ' ');
	put_octal(out, value, 1);
}

static void put_dest(lm_out_t *out, const lm_op_t *op)
{
	put_word(out, lm_isa_dest_names[op->dest & (LM_FIELD_VALUES(LM_ISA_DEST_BITS) - 1u)]);
}

/* MODE|index, or register|offset when the mode is undefined. */
static void put_address(lm_out_t *out, const lm_op_t *op)
{
	const char *mode = lm_amode_name((lm_amode_t)op->mode);

	if (mode == NULL) {
		put_number(out, op->reg);
		put_char(out, '|');
		put_octal(out, op->offset, 1);
		return;
	}
	put_word(out, mode);
	put_char(out, '|');
	put_octal(out, op->index, 1);
}

static void put_misc(lm_out_t *out, const lm_op_t *op)
{
	const lm_misc_info_t *info;

	if (op->dest_selects) {
		info = lm_misc_info(op->misc);
		put_word(out, info != NULL ? info->name : NULL);
	} else {
		put_dest(out, op);
	}
	if (op->has_operand)
		put_number(out, op->operand);
	put_str(out, " #");
	put_octal(out, op->misc, 1);
}

/* The operation and its operands, one case per form. */
static void put_body(lm_out_t *out, const lm_op_t *op, uint32_t pc)
{
	switch (op->form) {
	case LM_FORM_MAIN:
		put_word(out, op->name);
		put_dest(out, op);
		put_address(out, op);
		break;
	case LM_FORM_ND1:
	case LM_FORM_ND2:
	case LM_FORM_ND3:
	case LM_FORM_ND4:
		put_word(out, op->name);
		if (op->mode != LM_AMODE_NONE)
			put_address(out, op);
		break;
	case LM_FORM_BRANCH:
		put_word(out, op->name);
		if (op->status != LM_OP_INVALID)
			put_number(out, (int64_t)pc + op->branch_target);
		break;
	case LM_FORM_MISC:
		put_word(out, op->name);
		put_misc(out, op);
		break;
	case LM_FORM_AREFI:
		put_word(out, op->name);
		put_dest(out, op);
		put_number(out, op->operand);
		break;
	default:
		put_word(out, NULL);
		break;
	}
}

size_t lm_insn_format(char *buf, size_t size, const lm_op_t *op, uint32_t pc)
{
	lm_out_t out = {buf, size, 0};

	put_octal(&out, op->raw, 6);
	if (op->len == 2) {
		put_char(&out, ' ');
		put_octal(&out, op->ext, 6);
	} else {
		put_str(&out, "       ");
	}
	put_body(&out, op, pc);
	if (op->status == LM_OP_UNDEFINED)
		put_str(&out, " ; undefined");
	else if (op->status == LM_OP_INVALID)
		put_str(&out, " ; invalid");
	if (op->unverified)
		put_str(&out, " ; unverified");
	if (size > 0)
		out.buf[out.len < size ? out.len : size - 1] = '\0';
	return out.len;
}
