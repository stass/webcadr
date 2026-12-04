/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_MICRO_RECORD_H
#define LM_TOOL_MICRO_RECORD_H

/*
 * The micro record of docs/micro-record.md, version 1: T0's state after
 * each microinstruction step of a window. Three parts:
 *
 * - the sample, which turns the machine after a step into the 17 fields
 *   of an `S` line, and the digest over them (sections 3 and 4);
 * - the writer, which writes T0's record of a window (section 2);
 * - the reader and the comparison, which read two records, the
 *   reference's and T0's, as untrusted input and find the first line on
 *   which they differ.
 *
 * Every function but the sample reads or writes a stream only.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/cadr.h"

/* The fields of an `S` line, in line order (section 3). */
typedef enum lm_micro_field {
	LM_MICRO_STEP,
	LM_MICRO_UPC,
	LM_MICRO_NEXT,
	LM_MICRO_UNPC,
	LM_MICRO_FLAGS,
	LM_MICRO_WORD,
	LM_MICRO_DEST,
	LM_MICRO_OUT,
	LM_MICRO_Q,
	LM_MICRO_VMA,
	LM_MICRO_MD,
	LM_MICRO_LC,
	LM_MICRO_PDLP,
	LM_MICRO_PDLI,
	LM_MICRO_SPCP,
	LM_MICRO_SPC,
	LM_MICRO_IC,
	LM_MICRO_FIELDS
} lm_micro_field_t;

/* The flag bits of section 3. */
#define LM_MICRO_FLAG_PROM UINT64_C(01)
#define LM_MICRO_FLAG_INHIBITED UINT64_C(02)
#define LM_MICRO_FLAG_WRITTEN UINT64_C(04)
#define LM_MICRO_FLAG_INHIBIT UINT64_C(010)
#define LM_MICRO_FLAG_FAULT UINT64_C(020)
#define LM_MICRO_FLAG_INTERRUPT UINT64_C(040)
#define LM_MICRO_FLAG_PROMDISABLED UINT64_C(0100)

/* One `S` line: field[f] for each lm_micro_field_t f. */
typedef struct lm_micro_line {
	uint64_t field[LM_MICRO_FIELDS];
} lm_micro_line_t;

/* The field's name as the S line's legend spells it. */
const char *lm_micro_field_name(lm_micro_field_t f);

/*
 * The line for the step m has just completed, its count m->counts.steps
 * minus 1 (so m->counts.steps is at least 1). executed is what that step
 * executed (lm_step() leaves it in its measurement structure); interrupt
 * is whether the interrupt request is pending, which the bus answers.
 */
lm_micro_line_t lm_micro_sample(const lm_cadr_t *m, const lm_cadr_executed_t *executed,
                                bool interrupt);

/* FNV-1a 64, as the trace's (section 4). */
#define LM_MICRO_DIGEST_BASIS UINT64_C(0xcbf29ce484222325)
#define LM_MICRO_DIGEST_PRIME UINT64_C(0x100000001b3)

/* digest folded over line's 76 bytes: step and word 8, the rest 4, LE. */
uint64_t lm_micro_digest_fold(uint64_t digest, const lm_micro_line_t *line);

/* The first line of each producer's record. */
#define LM_MICRO_MAGIC_USIM "# usim micro record 1"
#define LM_MICRO_MAGIC_LM "# lm micro record 1"

/* The longest line, its LF not counted (the Ruby reader's limit less 1). */
#define LM_MICRO_LINE_MAX 255u

/*
 * The writer of a window: steps from `start`, `steps` of them (0: until
 * the run ends), with a `D` line every `every` steps (0: `S` lines).
 * Feed it each completed step's line in order with lm_micro_writer_step;
 * lines before the window are skipped. It writes `E` once the window is
 * complete; lm_micro_writer_done() then says so and the run can stop.
 * Call lm_micro_writer_end_run() when the run ends for any reason: it
 * writes the last `D` line and, for an open window, the `E` line. The
 * caller checks the stream for write errors.
 */
typedef struct lm_micro_writer {
	FILE *out;
	uint64_t start, steps, every;
	uint64_t count;           /* steps of the window written */
	uint64_t last;            /* the last step written, when count > 0 */
	uint64_t digest;
	bool digest_written;      /* a D line follows the last step written */
	bool ended;               /* the E line is written */
} lm_micro_writer_t;

void lm_micro_writer_start(lm_micro_writer_t *w, FILE *out, uint64_t start, uint64_t steps,
                           uint64_t every);
void lm_micro_writer_step(lm_micro_writer_t *w, const lm_micro_line_t *line);
bool lm_micro_writer_done(const lm_micro_writer_t *w);
void lm_micro_writer_end_run(lm_micro_writer_t *w);

/* A line of a record, after the header; comments are skipped. */
typedef enum lm_micro_kind {
	LM_MICRO_S,
	LM_MICRO_D,
	LM_MICRO_E
} lm_micro_kind_t;

typedef struct lm_micro_entry {
	lm_micro_kind_t kind;
	uint64_t line_number;     /* in the file, from 1 */
	lm_micro_line_t s;        /* S: the fields; D and E: s.field[LM_MICRO_STEP] only */
	uint64_t digest;          /* D */
} lm_micro_entry_t;

/*
 * The reader. A record is untrusted: the first line must be a known
 * header; every line must be printable ASCII ending in LF within
 * LM_MICRO_LINE_MAX bytes and one of the kinds of section 2; every number
 * must be in its form (decimal or octal without leading zeros, 16
 * lower-case hex digits) and fit its field's width; `S` steps must be
 * consecutive, `D` steps rise, the two kinds never mix, `E` names the
 * step after the last and nothing follows it. It holds one line at a time.
 */
typedef struct lm_micro_reader {
	FILE *in;
	uint64_t line_number;
	bool any;                 /* an S or D line was read */
	lm_micro_kind_t kind;     /* the kind of those lines, when any */
	uint64_t last;            /* the step of the last S or D line */
	bool ended;               /* the E line was read */
	char error[160];
} lm_micro_reader_t;

/* Reads the header; false with r->error set when it is not one. */
bool lm_micro_reader_open(lm_micro_reader_t *r, FILE *in);

/* 1 with *e set, 0 at the end of the stream, -1 with r->error set. */
int lm_micro_reader_next(lm_micro_reader_t *r, lm_micro_entry_t *e);

/*
 * The comparison of the reference's record with T0's, line by line over
 * the S, D and E lines.
 *
 * - SAME: every line equal and both records complete (each ends in E).
 * - DIFFER: the first pair of lines that differ; for S lines, `fields`
 *   has bit f set for each differing field f. For D lines (or a record
 *   that ends inside a digest window) the steps from `first_step` to the
 *   smaller of the two lines' steps hold the divergence.
 * - INCOMPLETE: every line both hold is equal, but one record ends
 *   without E (the run behind it ended before the window did). `side`
 *   names it, or both.
 * - REFUSED: a record is malformed, or the two are not records of the
 *   same window (other kinds of line, or other steps); `error` says
 *   which and why.
 */
typedef enum lm_micro_outcome {
	LM_MICRO_SAME,
	LM_MICRO_DIFFER,
	LM_MICRO_INCOMPLETE,
	LM_MICRO_REFUSED
} lm_micro_outcome_t;

typedef enum lm_micro_side {
	LM_MICRO_REFERENCE,
	LM_MICRO_T0,
	LM_MICRO_BOTH
} lm_micro_side_t;

typedef struct lm_micro_diff {
	lm_micro_outcome_t outcome;
	lm_micro_entry_t ref, t0; /* DIFFER: the two lines */
	uint32_t fields;          /* DIFFER of two S lines */
	uint64_t first_step;      /* DIFFER of a digest window */
	lm_micro_side_t side;     /* INCOMPLETE: the record that ends early */
	bool any;                 /* INCOMPLETE: lines were compared ... */
	uint64_t last;            /* ... and this is the last step they share */
	char error[200];          /* REFUSED */
} lm_micro_diff_t;

/*
 * Compares the two records. start is the window's first step, which a
 * record of D lines does not hold: the first D window begins there.
 */
lm_micro_outcome_t lm_micro_compare(FILE *ref, FILE *t0, uint64_t start, lm_micro_diff_t *d);

/*
 * Writes the report of d to out: numbers only (docs/microcode-engine.md
 * 4.4). A differing S line lists each differing field with both values,
 * then the executed word and its fields as cadr.json decodes them; a
 * differing digest window gives the window and the second pass that
 * records it in full.
 */
void lm_micro_report(FILE *out, const lm_micro_diff_t *d);

#endif
