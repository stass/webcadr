/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The FEF reader and disassembler (design.md section 5.2). A FEF is read
 * through a caller-supplied word reader, so the same code runs on the
 * memory funnel, a band or a state image; it does no I/O of its own and
 * builds freestanding.
 *
 * Every word read is untrusted. lm_fef_open checks a FEF's header against
 * the fef table (include/lm/fef_layout.h, from profiles/100/strata/fef.dl)
 * before anything else may use it, and the other functions take only an
 * lm_fef_t that lm_fef_open accepted. A FEF is read in place: nothing is
 * copied out of it but the header facts in lm_fef_t, and every later word
 * is read through the reader again.
 *
 * PCs count halfwords from the FEF's first word. Code runs from the start
 * PC up to, not including, the limit PC; the halfword at an even PC is the
 * low half of word PC/2.
 */

#ifndef LM_FEF_H
#define LM_FEF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/word.h"

/*
 * Reads the guest word at virtual address `vaddr` into *out. Returns 0 on
 * success and nonzero when the word cannot be read, for any reason. It
 * only inspects: an address the FEF names (any virtual address, as a
 * hostile length can name the last one) must not fault, page, touch a
 * device or change guest state; the reader fails instead.
 */
typedef int (*lm_word_read_t)(void *ctx, uint32_t vaddr, lm_q_t *out);

typedef struct lm_word_reader {
	lm_word_read_t read;
	void          *ctx;
} lm_word_reader_t;

typedef enum lm_fef_error {
	LM_FEF_OK,
	LM_FEF_EREAD,        /* the reader failed on a word that was needed */
	LM_FEF_EADDRESS,     /* the address is not a virtual address */
	LM_FEF_EDATA_TYPE,   /* the first word is not a DTP-HEADER */
	LM_FEF_EHEADER_TYPE, /* the header type is not %HEADER-TYPE-FEF */
	LM_FEF_EFAST_FEF,    /* a fast-FEF header type, which System 100 does
	                        not use (fef.dl fef_fast_fef) */
	LM_FEF_ESHORT,       /* the length leaves no word after the fixed
	                        header */
	LM_FEF_EEXTENT,      /* the FEF runs past the last virtual address */
	LM_FEF_ESTART_PC,    /* the start PC is in the fixed header or not
	                        below the limit PC */
	LM_FEF_EADL_ORIGIN,  /* a nonempty ADL starts in the fixed header */
	LM_FEF_EADL_END,     /* an ADL entry, or a word after one, is at or
	                        past the word holding the start PC */
	LM_FEF_EPC,          /* a PC outside the code */
	LM_FEF_EINDEX,       /* a word index outside the FEF */
	LM_FEF_ETRUNCATED,   /* a two-halfword instruction whose second
	                        halfword is at the limit PC */
	LM_FEF_ESTOPPED,     /* a callback stopped the walk */
	LM_FEF_ERROR_COUNT
} lm_fef_error_t;

/* A FEF that lm_fef_open accepted, and the header facts it read. */
typedef struct lm_fef {
	lm_word_reader_t reader;
	uint32_t addr;          /* virtual address of the first word */
	uint32_t length;        /* FEF-LENGTH, in words */
	uint32_t start_pc;      /* where code starts */
	uint32_t limit_pc;      /* where code ends (FEF-LIMIT-PC) */
	lm_q_t   header;        /* the header word, %FEFHI-IPC */
	lm_q_t   name;          /* the function name word, %FEFHI-FCTN-NAME */
	bool     no_adl;        /* %%FEFH-NO-ADL */
	bool     fast_arg;      /* %%FEFH-FAST-ARG */
	bool     specials_bound; /* %%FEFH-SV-BIND */
	bool     self_mapping;  /* %%FEFH-GET-SELF-MAPPING-TABLE */
	uint8_t  fast_min_args; /* the fast argument option's minimum and */
	uint8_t  fast_max_args; /* maximum, when fast_arg; else 0 */
	uint8_t  local_block_length; /* %%FEFHI-MS-LOCAL-BLOCK-LENGTH */

	/*
	 * The ADL (fef.dl fef_adl_location), read and walked (adl_read) unless
	 * both NO-ADL and FAST-ARG are set; entry by the ADL
	 * (docs/microcode-notes/instruction-contract.md 14.6) reads it whenever
	 * FAST-ARG is clear: its origin, in words from the FEF's first word
	 * (%%FEFHI-MS-ARG-DESC-ORG); its length, in entries
	 * (%%FEFHI-MS-BIND-DESC-LENGTH); and the word index one past the walk's
	 * last word, the origin when the ADL is empty. All 0 when not read.
	 */
	bool     adl_read;
	uint16_t adl_origin;
	uint16_t adl_length;
	uint32_t adl_end;

	/*
	 * Opening the FEF used a fact the fef table marks unverified: the ADL
	 * bounds, while LM_FEF_ADL_BOUNDS_UNVERIFIED is set.
	 */
	bool     unverified;
} lm_fef_t;

/*
 * Reads and checks the FEF whose first word is at `addr`, and fills *fef.
 * Checks, in order: the address is a virtual address; the first word is a
 * DTP-HEADER of header type FEF; the fixed header fits below the last
 * virtual address; the length leaves at least one word after the fixed
 * header and the FEF ends at or below the last virtual address;
 * the start PC lies after the fixed header and below the limit PC; unless
 * both NO-ADL and FAST-ARG are set, a nonempty ADL starts after the fixed
 * header and its walk (lm_fef_walk_adl) reads every entry, name and init word
 * before the word holding the start PC. Returns the first check that fails;
 * *fef is set only on LM_FEF_OK.
 */
lm_fef_error_t lm_fef_open(lm_word_reader_t reader, uint32_t addr,
    lm_fef_t *fef);

/*
 * The checks of lm_fef_open through the start PC, and only those: what
 * running the FEF's code relies on. Fills reader, addr, header, length,
 * start_pc and limit_pc of *fef, the rest 0, and only on LM_FEF_OK.
 */
lm_fef_error_t lm_fef_open_code(lm_word_reader_t reader, uint32_t addr,
    lm_fef_t *fef);

/* One ADL entry and the words after it (fef.dl fef_adl_entry_words). */
typedef struct lm_fef_adl_entry {
	uint32_t number;   /* 0 for the first entry */
	uint32_t index;    /* the entry's word index in the FEF */
	lm_q_t   entry;    /* the binding descriptor */
	bool     has_name; /* %%FEF-NAME-PRESENT holds FEF-NM-YES ... */
	lm_q_t   name;     /* ... and this word, after the entry, names it */
	bool     has_init; /* an optional or aux entry whose init option
	                      carries data ... */
	lm_q_t   init;     /* ... in this word, after the entry and name */
} lm_fef_adl_entry_t;

/* Called with each ADL entry; returns 0 to go on, nonzero to stop. */
typedef int (*lm_fef_adl_t)(void *ctx, const lm_fef_adl_entry_t *entry);

/*
 * Walks the ADL of a FEF lm_fef_open accepted: from the origin, reads an
 * entry, then its name word when its name field holds FEF-NM-YES's code,
 * then its init word when its argument syntax and init option are ones
 * adl_entry_words lists, and stops after adl_length entries. Returns
 * LM_FEF_OK after the last entry (at once when the ADL is empty or was
 * not read),
 * LM_FEF_ESTOPPED when `visit` stopped it, LM_FEF_EREAD, or
 * LM_FEF_EADL_END when a word to read is at or past the word holding the
 * start PC (possible only when the reader's words changed since
 * lm_fef_open).
 */
lm_fef_error_t lm_fef_walk_adl(const lm_fef_t *fef, lm_fef_adl_t visit,
    void *ctx);

/* Reads word `index` of the FEF: LM_FEF_EINDEX unless index < length. */
lm_fef_error_t lm_fef_word(const lm_fef_t *fef, uint32_t index, lm_q_t *out);

/* Reads the halfword at `pc`: LM_FEF_EPC unless start_pc <= pc < limit_pc. */
lm_fef_error_t lm_fef_fetch(const lm_fef_t *fef, uint32_t pc, uint16_t *out);

/*
 * Fetches and decodes the instruction at `pc`. LM_FEF_ETRUNCATED when it
 * is two halfwords long and its second halfword is at the limit PC; *op is
 * then the first halfword decoded alone, which the caller must not use as
 * an instruction.
 */
lm_fef_error_t lm_fef_insn(const lm_fef_t *fef, uint32_t pc, lm_op_t *op);

/* The longest name a namer gives an operand's word. */
#define LM_FEF_NAME_MAX 64

/*
 * Names the word a FEF operand addresses (docs/inside-view.md 3.3): writes
 * at most `size` (LM_FEF_NAME_MAX) printable ASCII characters to `name` and
 * returns how many, or 0 for no name. A count above `size` is no name.
 */
typedef struct lm_fef_namer {
	size_t (*name)(void *ctx, lm_q_t word, char *name, size_t size);
	void *ctx;
} lm_fef_namer_t;

/*
 * Enough for any line lm_fef_format_line writes: at most 9 PC digits, an
 * instruction under 128 bytes (decode tests) and one annotation: a fixed
 * header word's 1-digit index and name of at most 21 characters, or an
 * index of at most 4 digits, then an operand's name of at most
 * LM_FEF_NAME_MAX: 234 bytes at most.
 */
#define LM_FEF_LINE_MAX 256

/*
 * Formats the instruction at `pc` as one disassembly line without a
 * newline: the PC in octal, two spaces, the instruction as lm_insn_format
 * prints it, then the FEF's annotations, each after " ; ": the word a FEF
 * operand addresses (the header word's name for a fixed header word, then
 * the name `namer` gives the word or else its data type and pointer, or
 * that it is outside the FEF or unreadable), and a branch target outside
 * the code. A truncated instruction prints its first halfword and
 * " ; truncated". `namer` may be NULL: every operand then shows its data
 * type and pointer, and no word but the FEF's is read.
 *
 * Writes into `buf` as lm_insn_format does, stores the line's full length
 * in *len and the PC of the next instruction in *next. Returns LM_FEF_OK,
 * LM_FEF_ETRUNCATED (the line is written; *next is the limit PC), or
 * LM_FEF_EPC or LM_FEF_EREAD (the line is empty; *len is 0).
 */
lm_fef_error_t lm_fef_format_line(const lm_fef_t *fef, uint32_t pc,
    const lm_fef_namer_t *namer, char *buf, size_t size, size_t *len,
    uint32_t *next);

/*
 * Called with each line, NUL-terminated and without a newline, its
 * instruction's PC and the PC after it (the limit PC for a truncated last
 * instruction). Returns 0 to go on and nonzero to stop the walk.
 */
typedef int (*lm_fef_line_t)(void *ctx, uint32_t pc, uint32_t next, const char *line);

/*
 * Disassembles the FEF from the start PC to the limit PC, one line per
 * instruction, every halfword accounted for: an undefined or invalid
 * encoding is printed with its mark like any other, and each line is
 * formatted with `namer` (NULL for none) as lm_fef_format_line does.
 * Returns LM_FEF_OK after the last line, LM_FEF_ETRUNCATED after the line
 * of a truncated last instruction, LM_FEF_ESTOPPED when `emit` stopped it,
 * or LM_FEF_EREAD when a halfword could not be read.
 */
lm_fef_error_t lm_fef_disassemble(const lm_fef_t *fef,
    const lm_fef_namer_t *namer, lm_fef_line_t emit, void *ctx);

/* A short English description of an error. */
const char *lm_fef_strerror(lm_fef_error_t error);

#endif
