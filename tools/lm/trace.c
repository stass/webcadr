/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm trace and lm trace-compare (docs/microcode-engine.md 7.1;
 * docs/reference.md, Trace file): the version 3 boundary trace of T0 from
 * power-on, and its comparison with the reference adapter's.
 *
 *   lm trace [--full N] [--interval K] [--events LOG] --count N PROM DISK OUT
 *   lm trace-compare REFERENCE T0
 *
 * lm trace runs the machine of lm micro-record in deterministic time,
 * stopping at each boundary. It writes an I line for each of the first
 * `full` boundaries (default all), a D line every `interval` boundaries
 * (default 1000000) and one at the end, as the adapter does, and ends at
 * boundary `count` or at the first stop. It writes no X lines: the run's
 * events are not compared. With --events the run replays the event
 * log's keyboard words, mouse events and packets (micro_machine.h). The exit status is 0 when boundary `count`
 * was reached, 1 when the run stopped before it, 2 on a refused argument.
 *
 * lm trace-compare exits 0 when the traces' I and D lines are equal, 1
 * when they differ or one ends first, 2 when a trace is refused.
 */

#include "trace.h"
#include "cli.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "file.h"
#include "lockstep.h"
#include "micro_machine.h"

/* Budget units per call; the run returns at each boundary long before. */
#define SLICE (UINT64_C(1) << 32)

typedef struct options {
	uint64_t full, interval, count;
	const char *events; /* NULL: no event log replayed */
	const char *prom, *disk, *out;
} options_t;

static bool
parse_count(const char *text, uint64_t *value)
{
	uint64_t v = 0;

	if (*text == '\0')
		return false;
	for (; *text != '\0'; text++) {
		if (*text < '0' || *text > '9' || v > (UINT64_MAX - (uint64_t)(*text - '0')) / 10u)
			return false;
		v = v * 10u + (uint64_t)(*text - '0');
	}
	*value = v;
	return true;
}

/* A count given twice takes the last; --events is refused twice. */
static bool
take_option(options_t *o, const lm_cli_option_t *option)
{
	switch ((lm_trace_option_t)option->id) {
	case LM_TRACE_OPT_EVENTS:
		if (o->events != NULL)
			return false;
		o->events = option->value;
		return true;
	case LM_TRACE_OPT_FULL:
		return parse_count(option->value, &o->full);
	case LM_TRACE_OPT_INTERVAL:
		return parse_count(option->value, &o->interval);
	case LM_TRACE_OPT_COUNT:
		return parse_count(option->value, &o->count);
	}
	return false;
}

static bool
parse_options(const lm_cli_args_t *args, options_t *o)
{
	*o = (options_t){.full = UINT64_MAX, .interval = LM_TRACE_INTERVAL};
	for (size_t i = 0; i < args->noptions; i++)
		if (!take_option(o, &args->options[i]))
			return false;
	if (args->noperands != 3 || o->count == 0 || o->interval == 0)
		return false;
	o->prom = args->operands[0];
	o->disk = args->operands[1];
	o->out = args->operands[2];
	return true;
}

/*
 * The writer's state: the digest over the records so far, and the last D
 * line's count (UINT64_MAX before any, so a run that stops before boundary 1
 * still writes the end line, for count 0).
 */
typedef struct writer {
	FILE *out;
	uint64_t digest;
	uint64_t count; /* the last record's */
	uint64_t last_d;
} writer_t;

static void
write_d(writer_t *w, uint64_t step)
{
	fprintf(w->out, "D %" PRIu64 " %016" PRIx64 " %" PRIu64 "\n", w->count, w->digest, step);
	w->last_d = w->count;
}

static void
write_record(writer_t *w, const options_t *o, const lm_cadr_record_t *c, uint64_t step)
{
	w->digest = lm_cadr_record_digest_fold(w->digest, c);
	w->count = c->count;
	if (c->count <= o->full)
		fprintf(w->out, "I %" PRIu64 " %" PRIo32 " %" PRIo32 " %" PRIo32 " %" PRIo32 " %" PRIo32
		        " %" PRIo32 " %" PRIu64 "\n",
		        c->count, c->upc, c->pc, c->inst, c->sp, c->tos, c->fp, step);
	if (c->count % o->interval == 0)
		write_d(w, step);
}

/* Runs to boundary o->count, writing each record; true when it was reached. */
static bool
trace_run(lm_micro_machine_t *vm, const options_t *o, writer_t *w)
{
	const lm_cadr_t *m = lm_micro_machine_cadr(vm);

	for (;;) {
		lm_cadr_stop_t stop;
		lm_cadr_status_t status = lm_micro_machine_run(vm, SLICE, true, &stop);
		lm_cadr_record_t r;

		if (status == LM_CADR_BUDGET)
			continue;
		if (status != LM_CADR_BOUNDARY) {
			fprintf(stderr, "lm trace: the run stopped (status %d, cause %d) at upc %" PRIo32
			        " word %012" PRIo64 ", step %" PRIu64 "\n",
			        (int)status, (int)stop.cause, stop.upc, stop.word, m->counts.steps);
			return false;
		}
		if (lm_micro_machine_take_record(vm, &r) != LM_CADR_TAKE_RECORD) {
			fprintf(stderr, "lm trace: the boundary at step %" PRIu64 " (upc %" PRIo32
			        ", word %016" PRIo64 ") has not the adapter's shape\n",
			        m->counts.steps, stop.upc, stop.word);
			return false;
		}
		write_record(w, o, &r, m->counts.steps);
		if (r.count == o->count)
			return true;
	}
}

int
lm_trace_main(const lm_cli_args_t *args)
{
	options_t o;
	char error[256];
	lm_micro_machine_t *vm;
	writer_t w = {.digest = LM_CADR_RECORD_DIGEST_BASIS, .last_d = UINT64_MAX};
	bool reached;

	if (!parse_options(args, &o)) {
		return LM_EXIT_USAGE;
	}
	if ((vm = lm_micro_machine_power_on(o.prom, o.disk, NULL, error, sizeof(error))) == NULL ||
	    (o.events != NULL && !lm_micro_machine_replay(vm, o.events, error, sizeof error))) {
		fprintf(stderr, "lm trace: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	if ((w.out = lm_create_private(o.out)) == NULL) {
		fprintf(stderr, "lm trace: cannot create %s: %s\n", o.out, lm_create_strerror(errno));
		lm_micro_machine_free(vm);
		return 2;
	}
	fputs(LM_TRACE_MAGIC_LM_3 "\n"
	      "# D count digest step | I count upc pc inst sp tos fp step\n", w.out);
	reached = trace_run(vm, &o, &w);
	/*
	 * The end line carries the steps completed, one more when the run
	 * reached its boundary: the reference completes and counts that
	 * boundary's DISPATCH before it exits (docs/lockstep.md section 3).
	 * trace_run stops at a boundary before its DISPATCH executes, and a
	 * halt's step is already counted, so every other stop takes the steps
	 * as they are.
	 */
	if (w.count != w.last_d)
		write_d(&w, lm_micro_machine_cadr(vm)->counts.steps + (reached ? 1 : 0));
	lm_micro_machine_free(vm);
	bool failed = ferror(w.out) != 0;

	if (fclose(w.out) != 0 || failed) {
		fprintf(stderr, "lm trace: write error on %s\n", o.out);
		return 2;
	}
	return reached ? 0 : 1;
}

static void
report_line(const char *who, const lm_trace_line_t *l)
{
	const lm_record_t *r = &l->record;

	if (l->kind == LM_TRACE_I)
		printf("  %-9s I %" PRIu64 " upc %" PRIo32 " pc %" PRIo32 " inst %" PRIo32 " sp %" PRIo32
		       " tos %" PRIo32 " fp %" PRIo32 " step %" PRIu64 "\n",
		       who, l->count, r->upc, r->pc, r->inst, r->sp, r->tos, r->fp, l->step);
	else
		printf("  %-9s D %" PRIu64 " digest %016" PRIx64 " step %" PRIu64 "\n", who, l->count,
		       l->digest, l->step);
}

int
lm_trace_compare_main(const lm_cli_args_t *args)
{
	lm_trace_reader_t ref = {.path = args->noperands == 2 ? args->operands[0] : NULL};
	lm_trace_reader_t t0 = {.path = args->noperands == 2 ? args->operands[1] : NULL};
	lm_trace_diff_t d;
	int status = 2;

	if (args->noperands != 2)
		return LM_EXIT_USAGE;
	ref.f = fopen(ref.path, "r");
	t0.f = fopen(t0.path, "r");
	if (ref.f == NULL || t0.f == NULL) {
		fprintf(stderr, "lm trace-compare: cannot open %s\n", ref.f == NULL ? ref.path : t0.path);
	} else {
		switch (lm_trace_compare(&ref, &t0, &d)) {
		case LM_TRACE_SAME:
			printf("same: %" PRIu64 " I and D lines\n", d.compared);
			status = 0;
			break;
		case LM_TRACE_DIFFER:
			printf("differ after %" PRIu64 " equal lines, first in %s\n", d.compared, d.field);
			report_line("reference", &d.ref);
			report_line("T0", &d.t0);
			status = 1;
			break;
		case LM_TRACE_SHORT:
			printf("%s ends after %" PRIu64 " equal lines\n", d.ended, d.compared);
			status = 1;
			break;
		case LM_TRACE_BAD:
			fprintf(stderr, "lm trace-compare: %s:%" PRIu64 ": %s\n", d.path, d.lineno, d.rule);
			break;
		}
	}
	if (ref.f != NULL)
		fclose(ref.f);
	if (t0.f != NULL)
		fclose(t0.f);
	return status;
}
