/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The macroinstruction decoder (design.md section 6). Decode is a pure
 * function of one instruction halfword, plus the following halfword when
 * the instruction is two halfwords long. It reads no memory and no machine
 * state, accepts every 16-bit value, and never guesses: an encoding the
 * profile tables give no operation for decodes as LM_OP_UNDEFINED, one the
 * microcode traps on as LM_OP_INVALID.
 *
 * Every name, number and field layout comes from the generated tables
 * (src/isa/decode_tables.h, from profiles/100/strata/isa.dl and misc.json). A
 * decode that used a fact the tables mark unverified sets `unverified`.
 */

#ifndef LM_DECODE_H
#define LM_DECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Whether the encoding has an operation. INVALID is only the microcode's
 * opcode and branch dispatch trapping; an operand the tables leave
 * undefined is UNDEFINED even where a microcode handler traps on it.
 */
typedef enum lm_op_status {
	LM_OP_LEGAL,     /* the tables name an operation and its operand */
	LM_OP_UNDEFINED, /* the tables define no operation or no operand mode */
	LM_OP_INVALID    /* the microcode's dispatch traps (TRAP, ILLOP) */
} lm_op_status_t;

/*
 * The instruction's form: one per clause of the guest disassembler's
 * operations table, in its order. Which fields of lm_op_t a form uses is
 * given at each field.
 */
typedef enum lm_form {
	LM_FORM_ZERO,   /* the all-zero halfword, which the table leaves unnamed */
	LM_FORM_MAIN,   /* CALL, CALL0, MOVE, CAR ... : destination and address */
	LM_FORM_ND1,    /* arithmetic and logic: sub-opcode and address */
	LM_FORM_ND2,    /* comparisons and SETE: sub-opcode and address */
	LM_FORM_ND3,    /* binding, setting, PUSH-E, MOVEM, POP */
	LM_FORM_BRANCH, /* branch kind (sub-opcode) and displacement */
	LM_FORM_MISC,   /* miscellaneous instruction number and destination */
	LM_FORM_ND4,    /* stack closures, PUSH-NUMBER ...: sub-opcode */
	LM_FORM_AREFI,  /* array reference selected by the register field */
	LM_FORM_NONE    /* an opcode with no form */
} lm_form_t;

/* Operand address modes. */
typedef enum lm_amode {
	LM_AMODE_NONE,      /* the form has no address */
	LM_AMODE_FEF,       /* registers 0-3: a word of the FEF */
	LM_AMODE_QAQT,      /* register 4; unnamed by the disassembler, so it
	                       carries the microcode's dispatch label */
	LM_AMODE_LOCAL,     /* register 5 */
	LM_AMODE_ARG,       /* register 6 */
	LM_AMODE_SELF,      /* register 7, low offsets */
	LM_AMODE_SELF_MAP,  /* register 7, mapped offsets */
	LM_AMODE_PDL_POP,   /* register 7, the pop offset (one-word only) */
	LM_AMODE_UNDEFINED, /* a register and offset the tables leave undefined */
	LM_AMODE_COUNT
} lm_amode_t;

typedef struct lm_op {
	uint16_t raw;         /* the instruction halfword */
	uint16_t ext;         /* the second halfword when len is 2, else 0 */
	uint8_t  len;         /* length in halfwords: 1 or 2 */
	uint8_t  status;      /* lm_op_status_t */
	uint8_t  form;        /* lm_form_t */
	uint8_t  opcode;      /* the microcode's five-bit opcode field */
	uint8_t  sub;         /* ND1-ND4, BRANCH, MISC: sub-opcode; AREFI:
	                         register (`reg`) */
	uint8_t  dest;        /* MAIN, MISC, AREFI: destination field */
	bool     dest_selects; /* MISC: the destination field selects the
	                          operation (`name`), it is no destination */
	bool     unverified;  /* a fact used is marked unverified */

	/*
	 * The source address (MAIN, ND1-ND3 and the ND4 cases with one). A
	 * two-halfword instruction other than a branch takes its register and
	 * displacement from the second halfword (the extended address), as
	 * the disassembler does before it selects the form; AREFI reads both.
	 */
	uint8_t  mode;        /* lm_amode_t */
	uint8_t  reg;         /* register field */
	uint16_t offset;      /* offset field: 6 bits, or 10 when extended */
	uint16_t index;       /* the mode's index: the whole displacement for
	                         FEF one-word addresses, otherwise the offset,
	                         less the mode's base */

	uint16_t misc;        /* MISC: misc number, 0 to 1023 */
	uint16_t operand;     /* MISC: count (UNBIND, PDL-POP) or array index;
	                         AREFI: array index */
	bool     has_operand; /* `operand` is set */
	int32_t  branch_disp; /* BRANCH: the signed displacement */
	int32_t  branch_target; /* BRANCH: target PC less the instruction's PC */

	const char *name;     /* operation name from the tables, or NULL */
} lm_op_t;

/*
 * The opcode as the guest disassembler reads it (strata/isa.dl
 * isa_operations_opcode, the catalog's `encoding.opcode`): the narrow field,
 * widened when it is below the widening bound.
 */
unsigned lm_insn_opcode(uint16_t word);

/*
 * The instruction's length in halfwords, 1 or 2, from its first halfword
 * alone (the isa table's instruction_length).
 */
unsigned lm_insn_length(uint16_t word);

/*
 * Decodes the instruction `word`. `next` is the halfword after it; it is
 * read only when the instruction is two halfwords long, so a caller at the
 * end of the code may pass 0 when lm_insn_length(word) is 1.
 */
lm_op_t lm_decode(uint16_t word, uint16_t next);

/* An address mode's name ("FEF", "LOCAL" ...), or NULL for none. */
const char *lm_amode_name(lm_amode_t mode);

/* A miscellaneous instruction from the misc table. */
typedef struct lm_misc_info {
	const char *name;      /* instruction; names of conflicting entries
	                          are joined by "/" */
	uint8_t     arguments; /* argument symbols before &REST */
	int8_t      rest_arguments; /* symbols after &REST; -1 without &REST */
	bool        unverified; /* the table marks the entry unverified */
} lm_misc_info_t;

/* The misc table's entry for `number`, or NULL when it has none. */
const lm_misc_info_t *lm_misc_info(unsigned number);

/*
 * Formats one decoded instruction as a line of text without a newline: the
 * halfwords in octal, then the operation and its operands, then the status
 * and unverified marks after " ; ". Numbers are octal. A branch prints its
 * target, computed from `pc`, the instruction's halfword address.
 *
 * Writes at most `size` bytes including a terminating NUL (nothing when
 * `size` is 0, and `buf` may then be NULL), truncating the line, and
 * returns the line's full length, so a result >= size means it was cut.
 */
size_t lm_insn_format(char *buf, size_t size, const lm_op_t *op, uint32_t pc);

#endif
