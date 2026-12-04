/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The micro record (docs/micro-record.md); micro_record.h describes it. */

#include "micro_record.h"

#include <inttypes.h>
#include <stdarg.h>
#include <string.h>

#define BIT64(n) (UINT64_C(1) << (n))

/* instruction_stream lc: LC is 26 bits; need-fetch is the record's bit 31. */
#define LC_MASK LM_CADR_INDEX_MASK(26)
#define LC_NEED_FETCH (UINT32_C(1) << 31)
/* interrupt_control: the four stored bits, 29-26. */
#define IC_STORED                                                                              \
	(LM_CADR_INDEX_MASK(LM_CADR_IC_BYTE_MODE_POS + 1u - LM_CADR_IC_SEQUENCE_BREAK_POS)       \
	 << LM_CADR_IC_SEQUENCE_BREAK_POS)
#define UPC_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)
#define PDL_MASK LM_CADR_INDEX_MASK(LM_CADR_PDL_BUFFER_INDEX_BITS)
#define SPC_MASK LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_INDEX_BITS)
#define SPC_WORD_MASK LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_WORD_BITS)
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)

/* Each field's name, width in bits and bytes in the digest (sections 3, 4). */
static const struct {
	const char *name;
	unsigned bits;
	unsigned bytes;
} fields[LM_MICRO_FIELDS] = {
    [LM_MICRO_STEP] = {"step", 64, 8},  [LM_MICRO_UPC] = {"upc", 14, 4},
    [LM_MICRO_NEXT] = {"next", 14, 4},  [LM_MICRO_UNPC] = {"unpc", 14, 4},
    [LM_MICRO_FLAGS] = {"flags", 7, 4}, [LM_MICRO_WORD] = {"word", 48, 8},
    [LM_MICRO_DEST] = {"dest", 12, 4},  [LM_MICRO_OUT] = {"out", 32, 4},
    [LM_MICRO_Q] = {"q", 32, 4},        [LM_MICRO_VMA] = {"vma", 32, 4},
    [LM_MICRO_MD] = {"md", 32, 4},      [LM_MICRO_LC] = {"lc", 32, 4},
    [LM_MICRO_PDLP] = {"pdlp", 32, 4},  [LM_MICRO_PDLI] = {"pdli", 32, 4},
    [LM_MICRO_SPCP] = {"spcp", 5, 4},   [LM_MICRO_SPC] = {"spc", 19, 4},
    [LM_MICRO_IC] = {"ic", 32, 4},
};

const char *
lm_micro_field_name(lm_micro_field_t f)
{
	return f < LM_MICRO_FIELDS ? fields[f].name : "?";
}

/* The sample (section 3) */

lm_micro_line_t
lm_micro_sample(const lm_cadr_t *m, const lm_cadr_executed_t *x, bool interrupt)
{
	lm_micro_line_t l = {{0}};
	uint64_t *v = l.field;
	uint32_t ic = m->interrupt_control & IC_STORED;

	v[LM_MICRO_STEP] = m->counts.steps - 1u;
	v[LM_MICRO_UPC] = m->opc[0] & UPC_MASK;
	v[LM_MICRO_NEXT] = m->upc & UPC_MASK;
	v[LM_MICRO_UNPC] = m->pending.unpc & UPC_MASK;
	v[LM_MICRO_FLAGS] = (x->prom ? LM_MICRO_FLAG_PROM : 0) |
	                    (x->inhibited ? LM_MICRO_FLAG_INHIBITED : 0) |
	                    (x->written ? LM_MICRO_FLAG_WRITTEN : 0) |
	                    (m->pending.inhibit ? LM_MICRO_FLAG_INHIBIT : 0) |
	                    (m->page_fault ? LM_MICRO_FLAG_FAULT : 0) |
	                    (interrupt ? LM_MICRO_FLAG_INTERRUPT : 0) |
	                    ((lm_cadr_fetch_mode(m->fetch) & PROM_DISABLE) ? LM_MICRO_FLAG_PROMDISABLED : 0);
	v[LM_MICRO_WORD] = x->word & LM_CADR_WORD48_MASK; /* the step leaves 0 when inhibited */
	if (x->written) {
		v[LM_MICRO_DEST] = x->dest & LM_CADR_FIELD_MASK(LM_CADR_F_DESTINATION_SIZE);
		v[LM_MICRO_OUT] = x->out;
	}
	v[LM_MICRO_Q] = m->q;
	v[LM_MICRO_VMA] = m->vma;
	v[LM_MICRO_MD] = m->md;
	/* T0 holds LC, need-fetch and interrupt control apart; the record joins them. */
	v[LM_MICRO_LC] = (m->lc & LC_MASK) | ic | (m->need_fetch ? LC_NEED_FETCH : 0);
	v[LM_MICRO_PDLP] = m->pdl_pointer & PDL_MASK;
	v[LM_MICRO_PDLI] = m->pdl_index & PDL_MASK;
	v[LM_MICRO_SPCP] = m->spc_pointer & SPC_MASK;
	v[LM_MICRO_SPC] = m->spc[m->spc_pointer & SPC_MASK] & SPC_WORD_MASK;
	v[LM_MICRO_IC] = ic;
	return l;
}

uint64_t
lm_micro_digest_fold(uint64_t digest, const lm_micro_line_t *line)
{
	for (unsigned f = 0; f < LM_MICRO_FIELDS; f++) {
		for (unsigned i = 0; i < fields[f].bytes; i++) {
			digest ^= (line->field[f] >> (8u * i)) & 0xffu;
			digest *= LM_MICRO_DIGEST_PRIME;
		}
	}
	return digest;
}

/* The writer (section 2) */

void
lm_micro_writer_start(lm_micro_writer_t *w, FILE *out, uint64_t start, uint64_t steps,
                      uint64_t every)
{
	*w = (lm_micro_writer_t){
	    .out = out, .start = start, .steps = steps, .every = every,
	    .digest = LM_MICRO_DIGEST_BASIS};
	fprintf(out, "%s\n# window: start %" PRIu64 ", steps %" PRIu64 ", digest every %" PRIu64 "\n",
	        LM_MICRO_MAGIC_LM, start, steps, every);
}

static void
write_digest(lm_micro_writer_t *w)
{
	fprintf(w->out, "D %" PRIu64 " %016" PRIx64 "\n", w->last, w->digest);
	w->digest_written = true;
}

static void
write_end(lm_micro_writer_t *w)
{
	fprintf(w->out, "E %" PRIu64 "\n", w->last + 1u);
	w->ended = true;
}

void
lm_micro_writer_step(lm_micro_writer_t *w, const lm_micro_line_t *line)
{
	const uint64_t *v = line->field;

	if (w->ended || v[LM_MICRO_STEP] < w->start)
		return;
	w->count++;
	w->last = v[LM_MICRO_STEP];
	if (w->every == 0) {
		fprintf(w->out, "S %" PRIu64, v[LM_MICRO_STEP]);
		for (unsigned f = LM_MICRO_STEP + 1u; f < LM_MICRO_FIELDS; f++)
			fprintf(w->out, " %" PRIo64, v[f]);
		fputc('\n', w->out);
	} else {
		w->digest = lm_micro_digest_fold(w->digest, line);
		w->digest_written = false;
		if (w->count % w->every == 0 || w->count == w->steps)
			write_digest(w);
	}
	if (w->count == w->steps)
		write_end(w);
}

bool
lm_micro_writer_done(const lm_micro_writer_t *w)
{
	return w->ended;
}

void
lm_micro_writer_end_run(lm_micro_writer_t *w)
{
	if (w->ended || w->count == 0)
		return;
	if (w->every != 0 && !w->digest_written)
		write_digest(w);
	/* An open window is complete when the run ends; a bounded one is not. */
	if (w->steps == 0)
		write_end(w);
}

/* The reader */

static int
fail(lm_micro_reader_t *r, const char *format, ...)
{
	va_list ap;
	int n = snprintf(r->error, sizeof r->error, "line %" PRIu64 ": ", r->line_number);

	va_start(ap, format);
	if (n > 0 && (size_t)n < sizeof r->error)
		vsnprintf(r->error + n, sizeof r->error - (size_t)n, format, ap);
	va_end(ap);
	return -1;
}

/*
 * One line into buf, LF dropped: 1, or 0 at the end of the stream, or -1.
 * The bytes are printable ASCII, so a message may quote nothing unsafe.
 */
static int
read_line(lm_micro_reader_t *r, char buf[LM_MICRO_LINE_MAX + 1u])
{
	size_t n = 0;
	int c;

	r->line_number++;
	while ((c = getc(r->in)) != EOF) {
		if (c == '\n') {
			buf[n] = '\0';
			return 1;
		}
		if (c < 0x20 || c > 0x7e)
			return fail(r, "a byte that is not printable ASCII");
		if (n == LM_MICRO_LINE_MAX)
			return fail(r, "longer than %u bytes", LM_MICRO_LINE_MAX);
		buf[n++] = (char)c;
	}
	if (ferror(r->in))
		return fail(r, "read error");
	if (n != 0)
		return fail(r, "the last line has no LF");
	return 0;
}

static int
digit_value(char c, unsigned base)
{
	if (c >= '0' && c <= '9' && (unsigned)(c - '0') < base)
		return c - '0';
	if (base == 16 && c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

/*
 * A number at *p in base 8 or 10, without leading zeros, at most `bits`
 * wide; *p moves past it.
 */
static bool
parse_number(const char **p, unsigned base, unsigned bits, uint64_t *value)
{
	const char *s = *p;
	uint64_t v = 0;
	int d;

	if (digit_value(*s, base) < 0 || (s[0] == '0' && digit_value(s[1], base) >= 0))
		return false;
	for (; (d = digit_value(*s, base)) >= 0; s++) {
		if (v > (UINT64_MAX - (uint64_t)d) / base)
			return false;
		v = v * base + (uint64_t)d;
	}
	if (bits < 64 && (v >> bits) != 0)
		return false;
	*value = v;
	*p = s;
	return true;
}

static int
parse_step(lm_micro_reader_t *r, const char **p, uint64_t *step)
{
	if (!parse_number(p, 10, 64, step))
		return fail(r, "the step is not a decimal number of 64 bits");
	return 1;
}

static int
parse_s(lm_micro_reader_t *r, const char *p, lm_micro_entry_t *e)
{
	uint64_t *v = e->s.field;

	if (parse_step(r, &p, &v[LM_MICRO_STEP]) < 0)
		return -1;
	for (unsigned f = LM_MICRO_STEP + 1u; f < LM_MICRO_FIELDS; f++) {
		if (*p++ != ' ' || !parse_number(&p, 8, fields[f].bits, &v[f]))
			return fail(r, "field %s is missing or not an octal number of %u bits",
			            fields[f].name, fields[f].bits);
	}
	if (*p != '\0')
		return fail(r, "an S line has more than %u fields", (unsigned)LM_MICRO_FIELDS);
	return 1;
}

static int
parse_d(lm_micro_reader_t *r, const char *p, lm_micro_entry_t *e)
{
	uint64_t digest = 0;

	if (parse_step(r, &p, &e->s.field[LM_MICRO_STEP]) < 0)
		return -1;
	if (*p++ != ' ')
		return fail(r, "a D line has no digest");
	for (unsigned i = 0; i < 16; i++, p++) {
		int d = digit_value(*p, 16);

		if (d < 0)
			return fail(r, "the digest is not 16 lower-case hex digits");
		digest = (digest << 4) | (uint64_t)d;
	}
	if (*p != '\0')
		return fail(r, "the digest is not 16 lower-case hex digits");
	e->digest = digest;
	return 1;
}

static int
parse_e(lm_micro_reader_t *r, const char *p, lm_micro_entry_t *e)
{
	if (parse_step(r, &p, &e->s.field[LM_MICRO_STEP]) < 0)
		return -1;
	if (*p != '\0')
		return fail(r, "an E line holds more than its step");
	return 1;
}

/* The order rules of section 2 for e, which has been parsed. */
static int
check_order(lm_micro_reader_t *r, const lm_micro_entry_t *e)
{
	uint64_t step = e->s.field[LM_MICRO_STEP];

	if (e->kind == LM_MICRO_E) {
		if (!r->any || r->last == UINT64_MAX || step != r->last + 1u)
			return fail(r, "E %" PRIu64 " does not name the step after the last line's", step);
		r->ended = true;
		return 1;
	}
	if (r->any && r->kind != e->kind)
		return fail(r, "a record holds S lines or D lines, not both");
	if (r->any && e->kind == LM_MICRO_S && (r->last == UINT64_MAX || step != r->last + 1u))
		return fail(r, "step %" PRIu64 " follows step %" PRIu64, step, r->last);
	if (r->any && e->kind == LM_MICRO_D && step <= r->last)
		return fail(r, "digest at step %" PRIu64 " follows step %" PRIu64, step, r->last);
	r->any = true;
	r->kind = e->kind;
	r->last = step;
	return 1;
}

bool
lm_micro_reader_open(lm_micro_reader_t *r, FILE *in)
{
	char buf[LM_MICRO_LINE_MAX + 1u];

	int got;

	*r = (lm_micro_reader_t){.in = in};
	got = read_line(r, buf);
	if (got == 0)
		fail(r, "the record is empty");
	if (got != 1)
		return false;
	if (strcmp(buf, LM_MICRO_MAGIC_USIM) != 0 && strcmp(buf, LM_MICRO_MAGIC_LM) != 0) {
		fail(r, "not a micro record, version 1");
		return false;
	}
	return true;
}

int
lm_micro_reader_next(lm_micro_reader_t *r, lm_micro_entry_t *e)
{
	char buf[LM_MICRO_LINE_MAX + 1u];
	int got;

	while ((got = read_line(r, buf)) == 1) {
		if (r->ended)
			return fail(r, "a line follows the E line");
		if (buf[0] == '#')
			continue;
		*e = (lm_micro_entry_t){.line_number = r->line_number};
		if (buf[0] == 'S' && buf[1] == ' ') {
			e->kind = LM_MICRO_S;
			got = parse_s(r, buf + 2, e);
		} else if (buf[0] == 'D' && buf[1] == ' ') {
			e->kind = LM_MICRO_D;
			got = parse_d(r, buf + 2, e);
		} else if (buf[0] == 'E' && buf[1] == ' ') {
			e->kind = LM_MICRO_E;
			got = parse_e(r, buf + 2, e);
		} else {
			return fail(r, "not an S, D, E or comment line");
		}
		return got < 0 ? -1 : check_order(r, e);
	}
	return got;
}

/* The comparison */

static lm_micro_outcome_t
refuse(lm_micro_diff_t *d, const char *format, ...)
{
	va_list ap;

	d->outcome = LM_MICRO_REFUSED;
	va_start(ap, format);
	vsnprintf(d->error, sizeof d->error, format, ap);
	va_end(ap);
	return LM_MICRO_REFUSED;
}

static lm_micro_outcome_t
incomplete(lm_micro_diff_t *d, lm_micro_side_t side)
{
	d->outcome = LM_MICRO_INCOMPLETE;
	d->side = side;
	return LM_MICRO_INCOMPLETE;
}

static lm_micro_outcome_t
differ(lm_micro_diff_t *d, const lm_micro_entry_t *a, const lm_micro_entry_t *b)
{
	d->outcome = LM_MICRO_DIFFER;
	d->ref = *a;
	d->t0 = *b;
	return LM_MICRO_DIFFER;
}

/* Whether e can be a window's first line: an S line at start, a D line at or after it. */
static bool
begins_window(const lm_micro_entry_t *e, uint64_t start)
{
	uint64_t step = e->s.field[LM_MICRO_STEP];

	switch (e->kind) {
	case LM_MICRO_S:
		return step == start;
	case LM_MICRO_D:
		return step >= start;
	case LM_MICRO_E:
		return true; /* compared with the other record's line */
	}
	return false;
}

/*
 * D lines at other steps: the record with the smaller step must end there,
 * without E, its run having ended inside the window, which
 * lm_micro_writer_end_run() then digests short. Otherwise the two records
 * have other digest intervals or other windows. The D lines' own steps
 * bound the window reported, so the comparison needs no interval.
 */
static lm_micro_outcome_t
differ_short(lm_micro_diff_t *d, const lm_micro_entry_t *a, const lm_micro_entry_t *b,
             lm_micro_reader_t *shorter, const char *who)
{
	lm_micro_entry_t next;
	int got = lm_micro_reader_next(shorter, &next);

	if (got < 0)
		return refuse(d, "%s record: %s", who, shorter->error);
	if (got == 1)
		return refuse(d, "the records have other digest intervals or windows: D lines at steps %" PRIu64
		                 " and %" PRIu64,
		              a->s.field[LM_MICRO_STEP], b->s.field[LM_MICRO_STEP]);
	return differ(d, a, b);
}

lm_micro_outcome_t
lm_micro_compare(FILE *ref, FILE *t0, uint64_t start, lm_micro_diff_t *d)
{
	lm_micro_reader_t ra, rb;
	lm_micro_entry_t a, b;

	*d = (lm_micro_diff_t){.first_step = start};
	if (!lm_micro_reader_open(&ra, ref))
		return refuse(d, "reference record: %s", ra.error);
	if (!lm_micro_reader_open(&rb, t0))
		return refuse(d, "T0 record: %s", rb.error);
	for (;;) {
		int ga = lm_micro_reader_next(&ra, &a);
		int gb = lm_micro_reader_next(&rb, &b);

		if (ga < 0)
			return refuse(d, "reference record: %s", ra.error);
		if (gb < 0)
			return refuse(d, "T0 record: %s", rb.error);
		/*
		 * The reader refuses a line after E, so lines compared equal up
		 * to here leave a record that ran out first without its E.
		 */
		if (ga == 0 || gb == 0) {
			if (ga == 0 && gb == 0 && ra.ended && rb.ended)
				return d->outcome = LM_MICRO_SAME;
			if (ga == 0 && gb == 0 && !ra.ended && !rb.ended)
				return incomplete(d, LM_MICRO_BOTH);
			return incomplete(d, ga == 0 && !ra.ended ? LM_MICRO_REFERENCE : LM_MICRO_T0);
		}

		uint64_t sa = a.s.field[LM_MICRO_STEP], sb = b.s.field[LM_MICRO_STEP];

		if (!d->any && !(begins_window(&a, start) && begins_window(&b, start)))
			return refuse(d, "the records do not begin a window at step %" PRIu64, start);

		if (a.kind == LM_MICRO_E || b.kind == LM_MICRO_E) {
			if (a.kind != b.kind || sa != sb)
				return differ(d, &a, &b);
			continue;
		}
		if (a.kind != b.kind)
			return refuse(d, "the reference record holds %s lines and T0's %s lines",
			              a.kind == LM_MICRO_S ? "S" : "D", b.kind == LM_MICRO_S ? "S" : "D");
		if (a.kind == LM_MICRO_S) {
			if (sa != sb)
				return refuse(d, "the records cover other windows: reference line %" PRIu64
				                 " is step %" PRIu64 ", T0 line %" PRIu64 " step %" PRIu64,
				              a.line_number, sa, b.line_number, sb);
			for (unsigned f = 0; f < LM_MICRO_FIELDS; f++)
				if (a.s.field[f] != b.s.field[f])
					d->fields |= UINT32_C(1) << f;
			if (d->fields != 0)
				return differ(d, &a, &b);
		} else if (sa != sb) {
			return differ_short(d, &a, &b, sa < sb ? &ra : &rb, sa < sb ? "reference" : "T0");
		} else if (a.digest != b.digest) {
			return differ(d, &a, &b);
		} else {
			d->first_step = sa + 1u;
		}
		d->any = true;
		d->last = sa;
	}
}

/* The report (docs/microcode-engine.md 4.4: numbers only) */

/* The fields of each class of word, as cadr.json names them. */
#define ALL ((1u << LM_CADR_CLASS_ALU) | (1u << LM_CADR_CLASS_BYTE) | (1u << LM_CADR_CLASS_JUMP) | \
             (1u << LM_CADR_CLASS_DISPATCH))
#define ALU (1u << LM_CADR_CLASS_ALU)
#define BYTE (1u << LM_CADR_CLASS_BYTE)
#define JUMP (1u << LM_CADR_CLASS_JUMP)
#define DISPATCH (1u << LM_CADR_CLASS_DISPATCH)
/* report_word() reads each field as a uint32_t: any other type fails to compile. */
#define DECODED(name, classes)                                                                 \
	{#name, _Generic(((lm_cadr_fields_t *)0)->name, uint32_t: offsetof(lm_cadr_fields_t, name)), \
	 classes}

static const struct {
	const char *name;
	size_t offset;
	unsigned classes;
} decoded[] = {
    DECODED(opcode, ALL),
    DECODED(popj, ALL),
    DECODED(statistics, ALL),
    DECODED(ilong, ALL),
    DECODED(unused_47, ALL),
    DECODED(a_source, ALU | BYTE | JUMP),
    DECODED(dispatch_constant, DISPATCH),
    DECODED(m_functional, ALL),
    DECODED(m_address, ALL),
    DECODED(dest_a_select, ALU | BYTE),
    DECODED(dest_unused_24, ALU | BYTE),
    DECODED(dest_a_address, ALU | BYTE),
    DECODED(dest_functional, ALU | BYTE),
    DECODED(dest_m_address, ALU | BYTE),
    DECODED(output_bus, ALU),
    DECODED(misc, ALL),
    DECODED(alu_unused_9, ALU),
    DECODED(alu_conditional, ALU),
    DECODED(alu_function, ALU),
    DECODED(carry_in, ALU),
    DECODED(q_control, ALU),
    DECODED(byte_mode, BYTE),
    DECODED(byte_length_minus_1, BYTE),
    DECODED(rotation, BYTE | DISPATCH),
    DECODED(jump_new_pc, JUMP),
    DECODED(jump_transfer, JUMP),
    DECODED(jump_n, JUMP),
    DECODED(jump_invert, JUMP),
    DECODED(jump_test_kind, JUMP),
    DECODED(jump_test, JUMP),
    DECODED(dispatch_push_own_address, DISPATCH),
    DECODED(dispatch_advance_stream, DISPATCH),
    DECODED(dispatch_unused_23, DISPATCH),
    DECODED(dispatch_address, DISPATCH),
    DECODED(dispatch_map, DISPATCH),
    DECODED(dispatch_length, DISPATCH),
};

static void
report_word(FILE *out, const char *who, uint64_t word)
{
	lm_cadr_fields_t f = lm_cadr_decode(word);
	unsigned class = 1u << (f.opcode & 3u);
	unsigned column = 2;

	fprintf(out, "word executed (%s): %" PRIo64 "\n ", who, word);
	for (size_t i = 0; i < sizeof decoded / sizeof decoded[0]; i++) {
		uint32_t value;
		char item[64];
		int n;

		if ((decoded[i].classes & class) == 0)
			continue;
		memcpy(&value, (const char *)&f + decoded[i].offset, sizeof value);
		n = snprintf(item, sizeof item, " %s %" PRIo32, decoded[i].name, value);
		if (n < 0)
			continue;
		if (column + (unsigned)n > 78) {
			fputs("\n ", out);
			column = 2;
		}
		fputs(item, out);
		column += (unsigned)n;
	}
	fputc('\n', out);
}

static void
report_line(FILE *out, const char *who, const lm_micro_entry_t *e)
{
	fprintf(out, "%-9s line %" PRIu64 ": S %" PRIu64, who, e->line_number,
	        e->s.field[LM_MICRO_STEP]);
	for (unsigned f = LM_MICRO_STEP + 1u; f < LM_MICRO_FIELDS; f++)
		fprintf(out, " %" PRIo64, e->s.field[f]);
	fputc('\n', out);
}

static void
report_end(FILE *out, const char *who, const lm_micro_entry_t *e)
{
	uint64_t step = e->s.field[LM_MICRO_STEP];

	switch (e->kind) {
	case LM_MICRO_E:
		fprintf(out, "%-9s line %" PRIu64 ": the window ends; E %" PRIu64 "\n", who,
		        e->line_number, step);
		break;
	case LM_MICRO_D:
		fprintf(out, "%-9s line %" PRIu64 ": D %" PRIu64 " %016" PRIx64 "\n", who,
		        e->line_number, step, e->digest);
		break;
	case LM_MICRO_S:
		report_line(out, who, e);
		break;
	}
}

static void
report_steps(FILE *out, const lm_micro_diff_t *d)
{
	const lm_micro_line_t *a = &d->ref.s, *b = &d->t0.s;

	fprintf(out, "first divergence at step %" PRIu64 ", upc %" PRIo64 "\n",
	        a->field[LM_MICRO_STEP], a->field[LM_MICRO_UPC]);
	fprintf(out, "  %-6s %22s %22s\n", "field", "reference", "T0");
	for (unsigned f = 0; f < LM_MICRO_FIELDS; f++)
		if (d->fields & (UINT32_C(1) << f))
			fprintf(out, "  %-6s %22" PRIo64 " %22" PRIo64 "\n", fields[f].name, a->field[f],
			        b->field[f]);
	report_line(out, "reference", &d->ref);
	report_line(out, "T0", &d->t0);
	bool ref_executed = !(a->field[LM_MICRO_FLAGS] & LM_MICRO_FLAG_INHIBITED);
	bool t0_executed = !(b->field[LM_MICRO_FLAGS] & LM_MICRO_FLAG_INHIBITED);

	if (ref_executed)
		report_word(out, "reference", a->field[LM_MICRO_WORD]);
	if (t0_executed && (!ref_executed || b->field[LM_MICRO_WORD] != a->field[LM_MICRO_WORD]))
		report_word(out, "T0", b->field[LM_MICRO_WORD]);
}

/* The second pass that records steps first to last with S lines. */
static void
report_second_pass(FILE *out, uint64_t first, uint64_t last)
{
	uint64_t count = last - first + 1u;

	if (count == 0) {
		fputs("no second pass: the window is longer than 2^64 - 1 steps\n", out);
		return;
	}
	fprintf(out,
	        "second pass, both sides with S lines over steps %" PRIu64 " to %" PRIu64 ":\n"
	        "  reference: micro_start = %" PRIu64 ", micro_steps = %" PRIu64
	        ", micro_digest = 0\n"
	        "  T0: lm micro-record --start %" PRIu64 " --steps %" PRIu64 " --digest 0\n",
	        first, last, first, count, first, count);
}

/*
 * A difference that is not between two S lines. lm_micro_compare() has
 * checked that first_step is at most both lines' steps.
 */
static void
report_window(FILE *out, const lm_micro_diff_t *d)
{
	uint64_t sa = d->ref.s.field[LM_MICRO_STEP], sb = d->t0.s.field[LM_MICRO_STEP];

	if (d->ref.kind == LM_MICRO_E || d->t0.kind == LM_MICRO_E) {
		fputs("the records end differently\n", out);
		report_end(out, "reference", &d->ref);
		report_end(out, "T0", &d->t0);
	} else if (sa != sb) {
		uint64_t last = sa < sb ? sa : sb;

		fprintf(out,
		        "the %s record's run ended inside the window of steps %" PRIu64 " to %" PRIu64
		        ": steps %" PRIu64 " to %" PRIu64 " are not yet compared\n",
		        sa < sb ? "reference" : "T0", d->first_step, sa < sb ? sb : sa, d->first_step,
		        last);
		report_end(out, "reference", &d->ref);
		report_end(out, "T0", &d->t0);
		report_second_pass(out, d->first_step, last);
	} else {
		fprintf(out, "first divergence in steps %" PRIu64 " to %" PRIu64 "\n", d->first_step, sa);
		report_end(out, "reference", &d->ref);
		report_end(out, "T0", &d->t0);
		report_second_pass(out, d->first_step, sa);
	}
}

void
lm_micro_report(FILE *out, const lm_micro_diff_t *d)
{
	switch (d->outcome) {
	case LM_MICRO_SAME:
		fputs("the records are the same\n", out);
		break;
	case LM_MICRO_DIFFER:
		if (d->ref.kind == LM_MICRO_S && d->t0.kind == LM_MICRO_S)
			report_steps(out, d);
		else
			report_window(out, d);
		break;
	case LM_MICRO_INCOMPLETE:
		if (d->side == LM_MICRO_BOTH)
			fputs("both records are incomplete: they end with no E line", out);
		else
			fprintf(out, "the %s record is incomplete: it ends with no E line",
			        d->side == LM_MICRO_REFERENCE ? "reference" : "T0");
		if (d->any)
			fprintf(out, "; the records agree to step %" PRIu64, d->last);
		fputc('\n', out);
		break;
	case LM_MICRO_REFUSED:
		fprintf(out, "refused: %s\n", d->error);
		break;
	}
}
