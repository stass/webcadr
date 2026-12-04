/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The boundary record, its digest and the trace text (docs/lockstep.md 3
 * and 9). The trace is untrusted: every line is bounded, every field
 * checked against its width, and a message names the rule, never the
 * line's bytes.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/mem.h"
#include "lm/word.h"
#include "lockstep.h"

#define PC_MASK ((UINT32_C(1) << 26) - 1u)

static uint64_t
fold32(uint64_t h, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++) {
		h ^= (v >> (8u * i)) & 0xffu;
		h *= LM_DIGEST_PRIME;
	}
	return h;
}

uint64_t
lm_digest_fold(uint64_t digest, const lm_record_t *r)
{
	digest = fold32(digest, r->pc);
	digest = fold32(digest, r->sp);
	digest = fold32(digest, r->tos);
	return fold32(digest, r->fp);
}

bool
lm_record_take(const lm_t *vm, lm_record_t *r, lm_vaddr_t *va,
    lm_mem_status_t *status)
{
	const lm_state_t *s = &vm->state;
	uint32_t fef = lm_q_pointer(s->fef);
	/* fef is 25 bits and pc >> 1 below 2^31: the sum fits 32 bits. */
	lm_vaddr_t at = fef + (s->pc >> 1);
	lm_q_t tos, word;

	*r = (lm_record_t){
		.count = s->icount + 1u,
		.pc = (uint32_t)((4u * (uint64_t)fef + 2u * (uint64_t)s->pc) &
		    PC_MASK),
		.sp = s->sp,
		.fp = s->ap,
	};
	if ((*status = lm_mem_peek(s->sp, &tos)) != LM_MEM_OK) {
		*va = s->sp;
		return false;
	}
	if ((*status = lm_mem_peek(at, &word)) != LM_MEM_OK) {
		*va = at;
		return false;
	}
	r->tos = tos;
	r->inst = (s->pc & 1u) != 0 ? word >> 16 : word & 0xffffu;
	return true;
}

/* --- Trace text ---------------------------------------------------------- */

/*
 * A decimal count: digits only, no sign, no leading zero, within 64 bits,
 * followed by `end` (a space, which *p moves past, or the end of the line).
 */
static bool
decimal(const char **p, char end, uint64_t *out)
{
	const char *s = *p;
	uint64_t v = 0;

	if (*s < '0' || *s > '9' || (s[0] == '0' && s[1] >= '0' && s[1] <= '9'))
		return false;
	for (; *s >= '0' && *s <= '9'; s++) {
		unsigned d = (unsigned)(*s - '0');

		if (v > (UINT64_MAX - d) / 10u)
			return false;
		v = v * 10u + d;
	}
	if (*s != end)
		return false;
	*p = end == ' ' ? s + 1 : s;
	*out = v;
	return true;
}

/* An octal field of at most `bits` bits, followed by `end`. */
static bool
octal(const char **p, unsigned bits, char end, uint32_t *out)
{
	const char *s = *p;
	uint64_t v = 0;

	if (*s < '0' || *s > '7')
		return false;
	for (; *s >= '0' && *s <= '7'; s++) {
		v = v * 8u + (unsigned)(*s - '0');
		if (v >= (UINT64_C(1) << bits))
			return false;
	}
	if (*s != end)
		return false;
	*p = end == ' ' ? s + 1 : s;
	*out = (uint32_t)v;
	return true;
}

static const char *
parse_i(const char *p, unsigned version, lm_trace_line_t *out)
{
	lm_record_t *r = &out->record;

	if (!decimal(&p, ' ', &out->count))
		return "an I line's count is not a decimal count";
	r->count = out->count;
	if (!octal(&p, 32, ' ', &r->upc) || !octal(&p, 26, ' ', &r->pc) ||
	    !octal(&p, 16, ' ', &r->inst) || !octal(&p, 24, ' ', &r->sp) ||
	    !octal(&p, 32, ' ', &r->tos) || !octal(&p, 24, version == 3 ? ' ' : '\0', &r->fp))
		return "an I line is not `I count upc pc inst sp tos fp` "
		    "with octal fields within their widths";
	if (version == 3 && !decimal(&p, '\0', &out->step))
		return "a version 3 I line does not end in a decimal step";
	return NULL;
}

static const char *
parse_d(const char *p, unsigned version, lm_trace_line_t *out)
{
	uint64_t h = 0;

	if (!decimal(&p, ' ', &out->count))
		return "a D line's count is not a decimal count";
	for (unsigned i = 0; i < 16; i++, p++) {
		if (*p >= '0' && *p <= '9')
			h = h << 4 | (uint64_t)(*p - '0');
		else if (*p >= 'a' && *p <= 'f')
			h = h << 4 | (uint64_t)(*p - 'a' + 10);
		else
			return "a D line's digest is not 16 lower-case hex digits";
	}
	if (version == 3) {
		if (*p != ' ')
			return "a version 3 D line's digest is not followed by a step";
		p++;
		if (!decimal(&p, '\0', &out->step))
			return "a version 3 D line does not end in a decimal step";
	} else if (*p != '\0') {
		return "a D line's digest is not 16 lower-case hex digits";
	}
	out->digest = h;
	return NULL;
}

/* The six kinds of docs/reference.md, Trace file. */
static const char *const event_kinds[] = {"disk", "device", "tick", "timer",
    "input", "pending"};

static const char *
parse_x(const char *p, lm_trace_line_t *out)
{
	if (!decimal(&p, ' ', &out->count))
		return "an X line's count is not a decimal count";
	for (size_t i = 0; i < sizeof event_kinds / sizeof event_kinds[0]; i++)
		if (strcmp(p, event_kinds[i]) == 0) {
			out->event = event_kinds[i];
			return NULL;
		}
	return "an X line's kind is not one of the six";
}

const char *
lm_trace_parse(const char *line, unsigned version, lm_trace_line_t *out)
{
	*out = (lm_trace_line_t){.kind = LM_TRACE_COMMENT};
	if (line[0] == '#')
		return NULL;
	if (line[0] == '\0' || line[1] != ' ')
		return "not a D, I or X line";
	switch (line[0]) {
	case 'I':
		out->kind = LM_TRACE_I;
		return parse_i(line + 2, version, out);
	case 'D':
		out->kind = LM_TRACE_D;
		return parse_d(line + 2, version, out);
	case 'X':
		out->kind = LM_TRACE_X;
		return parse_x(line + 2, out);
	default:
		return "not a D, I or X line";
	}
}

/*
 * One LF-terminated line of at most LM_TRACE_LINE_MAX printable ASCII
 * bytes into buf. NULL, or the rule broken.
 */
static const char *
read_line(FILE *f, char buf[LM_TRACE_LINE_MAX + 1], bool *eof)
{
	size_t n = 0;
	int c;

	*eof = false;
	while ((c = getc(f)) != EOF && c != '\n') {
		if (n == LM_TRACE_LINE_MAX)
			return "a line is longer than 128 bytes";
		if (c < ' ' || c > '~')
			return "a line holds a byte that is not printable ASCII";
		buf[n++] = (char)c;
	}
	buf[n] = '\0';
	if (c == EOF) {
		if (ferror(f))
			return "the file cannot be read";
		if (n > 0)
			return "the last line does not end in LF";
		*eof = true;
	}
	return NULL;
}

lm_trace_read_t
lm_trace_next(lm_trace_reader_t *r, lm_trace_line_t *line,
    const char **rule)
{
	char *buf = r->text;
	bool eof;

	for (;;) {
		r->lineno++;
		if ((*rule = read_line(r->f, buf, &eof)) != NULL)
			return LM_TRACE_REFUSED;
		if (eof) {
			if (r->lineno == 1) {
				*rule = "the trace is empty";
				return LM_TRACE_REFUSED;
			}
			r->lineno--;
			return LM_TRACE_END;
		}
		if (r->lineno == 1) {
			if (strcmp(buf, LM_TRACE_MAGIC_USIM) == 0 || strcmp(buf, LM_TRACE_MAGIC_LM) == 0) {
				r->version = 2;
			} else if (strcmp(buf, LM_TRACE_MAGIC_USIM_3) == 0 ||
			           strcmp(buf, LM_TRACE_MAGIC_LM_3) == 0) {
				r->version = 3;
			} else {
				*rule = "the first line is not a version 2 or 3 trace header";
				return LM_TRACE_REFUSED;
			}
			*line = (lm_trace_line_t){.kind = LM_TRACE_COMMENT};
			if (r->comments)
				return LM_TRACE_LINE;
			continue;
		}
		if ((*rule = lm_trace_parse(buf, r->version, line)) != NULL)
			return LM_TRACE_REFUSED;
		if (line->kind == LM_TRACE_COMMENT) {
			if (r->comments)
				return LM_TRACE_LINE;
			continue;
		}
		if (r->any_count && line->count < r->last_count) {
			*rule = "a count decreases";
			return LM_TRACE_REFUSED;
		}
		if (line->kind == LM_TRACE_I && r->any_i &&
		    line->count <= r->last_i) {
			*rule = "an I count does not increase";
			return LM_TRACE_REFUSED;
		}
		r->any_count = true;
		r->last_count = line->count;
		if (line->kind == LM_TRACE_I) {
			r->any_i = true;
			r->last_i = line->count;
		}
		return LM_TRACE_LINE;
	}
}

/* --- Comparing two traces ------------------------------------------------- */

/* The next I or D line, X lines skipped: a run's events are not compared. */
static lm_trace_read_t
next_record(lm_trace_reader_t *r, lm_trace_line_t *line, const char **rule)
{
	lm_trace_read_t got;

	while ((got = lm_trace_next(r, line, rule)) == LM_TRACE_LINE && line->kind == LM_TRACE_X)
		;
	return got;
}

/* The first field in which two I or D lines differ, or NULL. */
static const char *
first_difference(const lm_trace_line_t *a, const lm_trace_line_t *b)
{
	const lm_record_t *x = &a->record, *y = &b->record;

	if (a->kind != b->kind)
		return "kind";
	if (a->count != b->count)
		return "count";
	if (a->kind == LM_TRACE_I) {
		if (x->upc != y->upc)
			return "upc";
		if (x->pc != y->pc)
			return "pc";
		if (x->inst != y->inst)
			return "inst";
		if (x->sp != y->sp)
			return "sp";
		if (x->tos != y->tos)
			return "tos";
		if (x->fp != y->fp)
			return "fp";
	} else if (a->digest != b->digest) {
		return "digest";
	}
	return a->step != b->step ? "step" : NULL;
}

/* A reader's refusal, named by its path and line. */
static lm_trace_verdict_t
refused(lm_trace_diff_t *d, const lm_trace_reader_t *r, const char *rule)
{
	d->path = r->path;
	d->lineno = r->lineno;
	d->rule = rule;
	return d->verdict = LM_TRACE_BAD;
}

lm_trace_verdict_t
lm_trace_compare(lm_trace_reader_t *ref, lm_trace_reader_t *t0, lm_trace_diff_t *d)
{
	*d = (lm_trace_diff_t){.verdict = LM_TRACE_SAME};
	for (;;) {
		const char *rule;
		lm_trace_read_t a = next_record(ref, &d->ref, &rule);

		if (a == LM_TRACE_REFUSED)
			return refused(d, ref, rule);

		lm_trace_read_t b = next_record(t0, &d->t0, &rule);

		if (b == LM_TRACE_REFUSED)
			return refused(d, t0, rule);
		if (ref->version != t0->version)
			return refused(d, t0, "the traces are of different versions");
		if (a == LM_TRACE_END && b == LM_TRACE_END)
			return d->verdict;
		if (a == LM_TRACE_END || b == LM_TRACE_END) {
			d->ended = a == LM_TRACE_END ? ref->path : t0->path;
			return d->verdict = LM_TRACE_SHORT;
		}
		if ((d->field = first_difference(&d->ref, &d->t0)) != NULL)
			return d->verdict = LM_TRACE_DIFFER;
		d->compared++;
	}
}
