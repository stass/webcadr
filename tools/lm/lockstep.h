/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_LOCKSTEP_H
#define LM_TOOL_LOCKSTEP_H

/*
 * The engine side of the lockstep differential (docs/lockstep.md): the
 * boundary record and its digest (section 3) and the trace text the
 * reference's adapter and `lm trace` write (sections 3 and 9). Pure but
 * for lm_record_take, which peeks guest memory and changes nothing, and
 * the trace reader, which reads a stream.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/interp.h"

/* The record of one boundary, in the adapter's fields. */
typedef struct lm_record {
	uint64_t count;   /* the boundary: icount + 1 */
	uint32_t upc;     /* the dispatch's microinstruction address; 0 here */
	uint32_t pc;      /* byte address, 26 bits */
	uint32_t inst;    /* the instruction halfword */
	uint32_t sp;
	uint32_t tos;     /* the word at sp */
	uint32_t fp;      /* ap */
} lm_record_t;

/* FNV-1a 64-bit (section 3). */
#define LM_DIGEST_BASIS UINT64_C(0xcbf29ce484222325)
#define LM_DIGEST_PRIME UINT64_C(0x100000001b3)

/* `digest` folded over pc, sp, tos and fp of r, each 32-bit little-endian. */
uint64_t lm_digest_fold(uint64_t digest, const lm_record_t *r);

/*
 * Takes the record of the boundary vm stands at: count, pc, sp and fp from
 * the state; tos and inst by lm_mem_peek. When a peek returns no word it
 * returns false with the address in *va and the peek's status in *status.
 */
bool lm_record_take(const lm_t *vm, lm_record_t *r, lm_vaddr_t *va,
    lm_mem_status_t *status);

/*
 * The trace's first line, for each producer and version (section 9;
 * docs/reference.md, Trace file): version 3 ends each D and I line in the
 * step count.
 */
#define LM_TRACE_MAGIC_USIM "# usim adapter trace 2"
#define LM_TRACE_MAGIC_LM "# lm trace 2"
#define LM_TRACE_MAGIC_USIM_3 "# usim adapter trace 3"
#define LM_TRACE_MAGIC_LM_3 "# lm trace 3"

/* The longest trace line, its LF not counted. */
#define LM_TRACE_LINE_MAX 128u

/* The default digest interval of the adapter (section 5.2). */
#define LM_TRACE_INTERVAL UINT64_C(1000000)

typedef enum lm_trace_kind {
	LM_TRACE_COMMENT,   /* a `#` line; the first only with `comments` */
	LM_TRACE_I,
	LM_TRACE_D,
	LM_TRACE_X,
} lm_trace_kind_t;

typedef struct lm_trace_line {
	lm_trace_kind_t kind;
	uint64_t count;        /* I, D, X */
	lm_record_t record;    /* I */
	uint64_t digest;       /* D */
	uint64_t step;         /* D and I of version 3: the microinstruction step */
	const char *event;     /* X: the kind, a static string */
} lm_trace_line_t;

/*
 * Parses one line of a version 2 or 3 trace, NUL-terminated and without
 * its LF, that is not the first. Returns NULL, or the rule the line breaks.
 */
const char *lm_trace_parse(const char *line, unsigned version, lm_trace_line_t *out);

/*
 * A trace read as a stream, in constant memory. Counts never decrease and
 * I counts increase. `path` names the file in messages. With `comments`
 * set the reader also returns the first line and the comment lines, as
 * LM_TRACE_COMMENT; `text` holds the line last read, without its LF.
 */
typedef struct lm_trace_reader {
	FILE *f;
	const char *path;
	bool comments;
	char text[LM_TRACE_LINE_MAX + 1];
	uint64_t lineno;
	unsigned version;  /* 2 or 3, from the first line */
	bool any_count;
	uint64_t last_count;
	bool any_i;
	uint64_t last_i;
} lm_trace_reader_t;

typedef enum lm_trace_read {
	LM_TRACE_LINE,      /* *line holds the next I, D or X line */
	LM_TRACE_END,       /* the end of the trace */
	LM_TRACE_REFUSED,   /* malformed; *rule says how, at r->lineno */
} lm_trace_read_t;

/*
 * Reads the next I, D or X line, checking the header on the first line
 * and skipping it and the comment lines unless r->comments is set.
 */
lm_trace_read_t lm_trace_next(lm_trace_reader_t *r, lm_trace_line_t *line,
    const char **rule);

typedef enum lm_trace_verdict {
	LM_TRACE_SAME,    /* every I and D line equal, both ended together */
	LM_TRACE_DIFFER,  /* ref and t0 differ first in `field` */
	LM_TRACE_SHORT,   /* `ended` ended while the other went on */
	LM_TRACE_BAD,     /* `path` breaks `rule` at `lineno` */
} lm_trace_verdict_t;

typedef struct lm_trace_diff {
	lm_trace_verdict_t verdict;
	uint64_t compared;               /* I and D lines found equal */
	lm_trace_line_t ref, t0;         /* the lines last read */
	const char *field;               /* DIFFER */
	const char *ended;               /* SHORT: the path of the trace that ended */
	const char *path, *rule;         /* BAD */
	uint64_t lineno;                 /* BAD */
} lm_trace_diff_t;

/*
 * Compares two traces of one version line by line over their I and D
 * lines, every field and the step included; X lines and comments are not
 * compared. Both readers are fresh.
 */
lm_trace_verdict_t lm_trace_compare(lm_trace_reader_t *ref, lm_trace_reader_t *t0,
    lm_trace_diff_t *d);

#endif
