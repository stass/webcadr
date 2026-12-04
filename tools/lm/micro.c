/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* lm micro-record, lm micro-compare and lm boot; micro.h describes them. */

#include "micro.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "file.h"
#include "micro_machine.h"
#include "micro_record.h"
#include "tv_dump.h"

/* The options both commands take; a count is decimal, 64 bits at most. */
typedef struct options {
	uint64_t start, steps, digest;
	bool has_steps;
	const char *events;       /* record: the event log replayed, or NULL */
	int first;                /* the first operand in argv */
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

/*
 * Parses the options of argv; `record` allows --steps, --digest and
 * --events. A count given twice takes the last; --events is refused twice.
 */
static bool
parse_options(int argc, char **argv, bool record, options_t *o)
{
	int i = 0;

	*o = (options_t){0};
	for (; i + 1 < argc && strncmp(argv[i], "--", 2) == 0; i += 2) {
		uint64_t *target = NULL;

		if (record && strcmp(argv[i], "--events") == 0) {
			if (o->events != NULL)
				return false;
			o->events = argv[i + 1];
			continue;
		}
		if (strcmp(argv[i], "--start") == 0)
			target = &o->start;
		else if (record && strcmp(argv[i], "--steps") == 0)
			target = &o->steps;
		else if (record && strcmp(argv[i], "--digest") == 0)
			target = &o->digest;
		if (target == NULL || !parse_count(argv[i + 1], target))
			return false;
		o->has_steps |= target == &o->steps;
	}
	o->first = i;
	return true;
}

static const char *
status_name(lm_cadr_status_t status)
{
	switch (status) {
	case LM_CADR_OK: return "OK";
	case LM_CADR_BUDGET: return "BUDGET";
	case LM_CADR_BOUNDARY: return "BOUNDARY";
	case LM_CADR_UNIMPLEMENTED: return "UNIMPLEMENTED";
	case LM_CADR_HALT: return "HALT";
	case LM_CADR_FAULT: return "FAULT";
	}
	return "?";
}

static const char *
cause_name(lm_cadr_cause_t cause)
{
	switch (cause) {
	case LM_CADR_CAUSE_NONE: return "none";
	case LM_CADR_CAUSE_S1_STATISTICS: return "S1 statistics bit";
	case LM_CADR_CAUSE_S2_M_SOURCE: return "S2 functional source";
	case LM_CADR_CAUSE_S3_DEST_UNUSED_24: return "S3 destination bit 24";
	case LM_CADR_CAUSE_S4_DEST_FUNCTIONAL: return "S4 functional destination";
	case LM_CADR_CAUSE_S5_POP_AND_PUSH: return "S5 pop and push";
	case LM_CADR_CAUSE_S6_JUMP_TEST: return "S6 JUMP condition";
	case LM_CADR_CAUSE_S7_POPJ: return "S7 POPJ";
	case LM_CADR_CAUSE_ACCESS: return "access";
	case LM_CADR_CAUSE_INVARIANT: return "invariant";
	case LM_CADR_CAUSE_HALT: return "halt";
	case LM_CADR_CAUSE_NO_MICROLOAD: return "no microload record";
	}
	return "?";
}

/* A stop's cause, address and word, and the access an ACCESS stop names. */
static void
print_stop_detail(FILE *out, const lm_cadr_stop_t *stop)
{
	fprintf(out, "%s, upc %" PRIo32 ", word %" PRIo64, cause_name(stop->cause), stop->upc,
	        stop->word);
	if (stop->cause == LM_CADR_CAUSE_ACCESS)
		fprintf(out, ", request %d, address %" PRIo32 "%s, detail %" PRIo32,
		        (int)stop->request, stop->access.address,
		        stop->access.write ? " (write)" : "", stop->access.detail);
	fputc('\n', out);
}

static void
report_stop(const lm_cadr_stop_t *stop, uint64_t step)
{
	fprintf(stderr, "lm micro-record: T0 stopped %s at step %" PRIu64 ": ",
	        status_name(stop->status), step);
	print_stop_detail(stderr, stop);
}

/* Runs vm until the window is written or T0 stops; true when it is written. */
static bool
record_window(lm_micro_machine_t *vm, lm_micro_writer_t *w)
{
	const lm_cadr_t *m = lm_micro_machine_cadr(vm);

	while (!lm_micro_writer_done(w)) {
		uint64_t before = m->counts.steps;
		lm_cadr_stop_t stop;
		lm_cadr_status_t status = lm_micro_machine_step(vm, &stop);

		/*
		 * A step that completed is recorded, a halting one included. An
		 * access stop also counts the step, but the access did nothing
		 * and the state it leaves is not the CADR's, so it is not.
		 */
		if (m->counts.steps != before &&
		    (status == LM_CADR_BUDGET || status == LM_CADR_HALT)) {
			lm_micro_line_t line = lm_micro_sample(m, lm_micro_machine_executed(vm),
			                                       lm_micro_machine_interrupt(vm));

			lm_micro_writer_step(w, &line);
		}
		if (status != LM_CADR_BUDGET) {
			report_stop(&stop, before);
			break;
		}
	}
	lm_micro_writer_end_run(w);
	return lm_micro_writer_done(w);
}

int
lm_micro_record_main(int argc, char **argv)
{
	options_t o;
	char error[256];
	lm_micro_machine_t *vm;
	lm_micro_writer_t w;
	FILE *out;
	bool complete;

	if (!parse_options(argc, argv, true, &o) || argc - o.first != 3 || !o.has_steps ||
	    o.steps == 0 || o.start > UINT64_MAX - o.steps) {
		fputs("usage: lm micro-record [--start N] --steps N [--digest K] [--events LOG] "
		      "PROM DISK OUT\n",
		      stderr);
		return 2;
	}
	vm = lm_micro_machine_power_on(argv[o.first], argv[o.first + 1], error, sizeof error);
	if (vm == NULL || (o.events != NULL && !lm_micro_machine_replay(vm, o.events, error, sizeof error))) {
		fprintf(stderr, "lm micro-record: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	out = lm_create_private(argv[o.first + 2]);
	if (out == NULL) {
		fprintf(stderr, "lm micro-record: cannot create %s\n", argv[o.first + 2]);
		lm_micro_machine_free(vm);
		return 2;
	}
	lm_micro_writer_start(&w, out, o.start, o.steps, o.digest);
	complete = record_window(vm, &w);
	lm_micro_machine_free(vm);
	if (ferror(out) || fclose(out) != 0) {
		fprintf(stderr, "lm micro-record: write error on %s\n", argv[o.first + 2]);
		return 2;
	}
	return complete ? 0 : 1;
}

int
lm_micro_compare_main(int argc, char **argv)
{
	options_t o;
	FILE *ref, *t0;
	lm_micro_diff_t d;

	if (!parse_options(argc, argv, false, &o) || argc - o.first != 2) {
		fputs("usage: lm micro-compare [--start N] REFERENCE T0\n", stderr);
		return 2;
	}
	ref = fopen(argv[o.first], "rb");
	t0 = fopen(argv[o.first + 1], "rb");
	if (ref == NULL || t0 == NULL) {
		fprintf(stderr, "lm micro-compare: cannot open %s\n",
		        ref == NULL ? argv[o.first] : argv[o.first + 1]);
		if (ref != NULL)
			fclose(ref);
		if (t0 != NULL)
			fclose(t0);
		return 2;
	}
	lm_micro_compare(ref, t0, o.start, &d);
	fclose(ref);
	fclose(t0);
	lm_micro_report(stdout, &d);
	switch (d.outcome) {
	case LM_MICRO_SAME: return 0;
	case LM_MICRO_REFUSED: return 2;
	default: return 1;
	}
}

/* --- lm boot ---------------------------------------------------------------- */

/*
 * Steps between two deliveries of the host's time under interactive time:
 * well under a 60 Hz tick of host time at T0's speed, so the guest sees
 * the ticks the host's time gives (engine 9.2).
 */
#define INTERACTIVE_SLICE UINT64_C(50000)

typedef struct boot_options {
	uint64_t steps;      /* 0: no step limit */
	uint64_t boundaries; /* 0: no boundary to stop at */
	const char *screen;  /* NULL: no screen dump */
	const char *events;  /* NULL: no event log replayed */
	const char *load;    /* NULL: the run starts at power-on */
	const char *save;    /* NULL: no state image saved at the stop */
	bool interactive;
	const char *prom, *disk;
} boot_options_t;

/*
 * At least one of --steps and --boundaries, each a positive count; every
 * option at most once; --events only under deterministic time, which
 * delivers it. --load-state starts the run from a state image instead of
 * power-on; --boundaries counts from power-on either way, --steps from
 * the run's start. --save-state saves the machine where the run stopped.
 */
static bool
parse_boot_options(int argc, char **argv, boot_options_t *o)
{
	int i = 0;

	*o = (boot_options_t){0};
	for (; i < argc && strncmp(argv[i], "--", 2) == 0; i++) {
		const char *name = argv[i];
		uint64_t *count = strcmp(name, "--steps") == 0        ? &o->steps
		                  : strcmp(name, "--boundaries") == 0 ? &o->boundaries
		                                                      : NULL;

		if (strcmp(name, "--interactive") == 0) {
			if (o->interactive)
				return false;
			o->interactive = true;
			continue;
		}
		/* Every other option takes the next argument as its value. */
		if (++i >= argc)
			return false;
		if (count != NULL) {
			if (*count != 0 || !parse_count(argv[i], count) || *count == 0)
				return false;
		} else if (strcmp(name, "--screen") == 0 && o->screen == NULL) {
			o->screen = argv[i];
		} else if (strcmp(name, "--events") == 0 && o->events == NULL) {
			o->events = argv[i];
		} else if (strcmp(name, "--load-state") == 0 && o->load == NULL) {
			o->load = argv[i];
		} else if (strcmp(name, "--save-state") == 0 && o->save == NULL) {
			o->save = argv[i];
		} else {
			return false;
		}
	}
	if (argc - i != 2 || (o->steps == 0 && o->boundaries == 0) ||
	    (o->interactive && o->events != NULL))
		return false;
	o->prom = argv[i];
	o->disk = argv[i + 1];
	return true;
}

/* The host's monotonic time in microseconds. */
static uint64_t
monotonic_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * UINT64_C(1000000) + (uint64_t)ts.tv_nsec / UINT64_C(1000);
}

/*
 * Runs vm until it has taken o->steps steps (BUDGET), it stands at
 * boundary o->boundaries (BOUNDARY: the boundary whose record count,
 * icount + 1, is that number, where the reference's stop_at stops), or it
 * stops. A call's budget is the steps left, and a step costs at least one
 * unit, so no call oversteps; a call that ends early on device work's
 * units is followed by another. Under interactive time the host's time is
 * delivered after each return of the run loop, at most INTERACTIVE_SLICE
 * steps apart.
 */
static lm_cadr_status_t
boot_run(lm_micro_machine_t *vm, const boot_options_t *o, lm_cadr_stop_t *stop)
{
	const lm_cadr_t *m = lm_micro_machine_cadr(vm);
	uint64_t left = o->steps != 0 ? o->steps : UINT64_MAX;
	uint64_t start = monotonic_us(), vtime = m->counts.vtime;

	for (;;) {
		uint64_t before = m->counts.steps;
		uint64_t budget = o->interactive && left > INTERACTIVE_SLICE ? INTERACTIVE_SLICE : left;
		lm_cadr_status_t status = lm_micro_machine_run(vm, budget, o->boundaries != 0, stop);

		left -= m->counts.steps - before;
		if (status == LM_CADR_BOUNDARY && m->counts.icount + 1u >= o->boundaries)
			return status;
		if (status != LM_CADR_BOUNDARY && status != LM_CADR_BUDGET)
			return status;
		if (left == 0) {
			*stop = (lm_cadr_stop_t){.status = LM_CADR_BUDGET};
			return LM_CADR_BUDGET;
		}
		if (o->interactive)
			lm_micro_machine_advance_time(vm, vtime + (monotonic_us() - start));
	}
}

int
lm_boot_main(int argc, char **argv)
{
	boot_options_t o;
	char error[256];
	lm_micro_machine_t *vm;
	lm_cadr_stop_t stop;
	lm_cadr_status_t status;
	const lm_cadr_t *m;
	FILE *screen = NULL;
	bool dumped = true;

	if (!parse_boot_options(argc, argv, &o)) {
		fputs("usage: lm boot [--steps N] [--boundaries B] [--screen OUT] "
		      "[--events LOG | --interactive] [--load-state IN] [--save-state OUT] PROM DISK\n",
		      stderr);
		return 2;
	}
	vm = lm_micro_machine_power_on(o.prom, o.disk, error, sizeof error);
	/* The log is replayed from power-on; a loaded image's event count says where it resumes. */
	if (vm == NULL || (o.events != NULL && !lm_micro_machine_replay(vm, o.events, error, sizeof error)) ||
	    (o.load != NULL && !lm_micro_machine_load_state(vm, o.load, error, sizeof error))) {
		fprintf(stderr, "lm boot: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	/* Created before the run, so a long run never ends at a refused file. */
	if (o.screen != NULL && (screen = lm_create_private(o.screen)) == NULL) {
		fprintf(stderr, "lm boot: cannot create %s\n", o.screen);
		lm_micro_machine_free(vm);
		return 2;
	}
	if (o.interactive)
		lm_micro_machine_set_interactive(vm);
	status = boot_run(vm, &o, &stop);
	m = lm_micro_machine_cadr(vm);
	printf("stop %s: ", status_name(status));
	print_stop_detail(stdout, &stop);
	printf("steps %" PRIu64 "\nicount %" PRIu64 "\nvtime %" PRIu64 "\nevents %" PRIu64
	       "\ntv mode %" PRIo32 "\n",
	       m->counts.steps, m->counts.icount, m->counts.vtime, m->counts.events_delivered,
	       lm_micro_machine_tv(vm)->mode);
	if (screen != NULL)
		dumped = lm_tv_dump(screen, lm_micro_machine_tv(vm), LM_CADR_TV_REFERENCE_HEIGHT);
	if (o.save != NULL && !lm_micro_machine_save_state(vm, o.save, error, sizeof error)) {
		fprintf(stderr, "lm boot: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	lm_micro_machine_free(vm);
	if (!dumped) {
		/*
		 * The partial file stays: the path may name another file by now,
		 * so removing it by name could remove that one.
		 */
		fprintf(stderr, "lm boot: write error on %s\n", o.screen);
		return 2;
	}
	return status == LM_CADR_BUDGET || status == LM_CADR_BOUNDARY ? 0 : 1;
}
