/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* lm micro-record, lm micro-compare and lm boot; micro.h describes them. */

#include "micro.h"
#include "cli.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "file.h"
#include "micro_machine.h"
#include "measure.h"
#include "micro_record.h"
#include "peer_host.h"
#include "tv_dump.h"
#include "lm/peer.h"
#include "lm/upload.h"

/* The options both commands take; a count is decimal, 64 bits at most. */
typedef struct options {
	uint64_t start, steps, digest;
	bool has_steps;
	const char *events;       /* record: the event log replayed, or NULL */
	int first;                /* the first operand in argv */
} options_t;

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
		if (target == NULL || !lm_parse_count(argv[i + 1], target))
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
	case LM_CADR_CAUSE_S3_DEST_UNUSED_24: return "S3 destination bit 24, bit 25 clear";
	case LM_CADR_CAUSE_S4_DEST_FUNCTIONAL: return "S4 functional destination";
	case LM_CADR_CAUSE_S5_POP_AND_PUSH: return "S5 pop and push";
	case LM_CADR_CAUSE_S6_JUMP_TEST: return "S6 JUMP condition";
	case LM_CADR_CAUSE_S7_POPJ: return "S7 POPJ";
	case LM_CADR_CAUSE_ACCESS: return "access";
	case LM_CADR_CAUSE_INVARIANT: return "invariant";
	case LM_CADR_CAUSE_HALT: return "halt";
	case LM_CADR_CAUSE_NO_MICROLOAD: return "no microload record";
	case LM_CADR_CAUSE_DUE_ADVANCE: return "LC write or cycle in a due advance";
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
		return LM_EXIT_USAGE;
	}
	vm = lm_micro_machine_power_on(argv[o.first], argv[o.first + 1], error, sizeof error);
	if (vm == NULL || (o.events != NULL && !lm_micro_machine_replay(vm, o.events, error, sizeof error))) {
		fprintf(stderr, "lm micro-record: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	out = lm_create_private(argv[o.first + 2]);
	if (out == NULL) {
		fprintf(stderr, "lm micro-record: cannot create %s: %s\n", argv[o.first + 2], lm_create_strerror(errno));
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
		return LM_EXIT_USAGE;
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
 * The most steps between two deliveries of the host's time under
 * interactive time (boot_run): well under a 60 Hz tick of host time at
 * T0's speed, so the guest sees the ticks the host's time gives (engine
 * 9.2).
 */
#define INTERACTIVE_SLICE UINT64_C(50000)

/*
 * The most steps between two looks at the progress line under
 * deterministic time (boot_run), and the host time between two progress
 * lines: a slice takes a few milliseconds at T0's speed.
 */
#define PROGRESS_SLICE UINT64_C(1000000)
#define PROGRESS_US UINT64_C(1000000)

/* The most --save-state-at options one run takes: a fixed table, ample for a session's checkpoints. */
#define MAX_SAVES 16u

/* --save-state-at B:OUT: the machine saved to path when it stands at boundary B. */
typedef struct save_at {
	uint64_t boundary;
	const char *path;
} save_at_t;

typedef struct boot_options {
	uint64_t steps;      /* 0: no step limit */
	uint64_t boundaries; /* 0: no boundary to stop at */
	const char *screen;  /* NULL: no screen dump */
	const char *events;  /* NULL: no event log replayed */
	const char *load;    /* NULL: the run starts at power-on */
	const char *save;    /* NULL: no state image saved at the stop */
	const char *measure; /* NULL: no measurement file */
	save_at_t saves[MAX_SAVES]; /* images saved on the way, boundaries increasing */
	size_t nsaves;
	bool interactive;
	const char *pack;    /* NULL: no Chaosnet peer */
	bool has_start_time; /* the peer's start time, deterministic only */
	uint64_t start_time;
	bool peer_trace;     /* trace the peer's packets on stderr */
	const char *uploads[LM_UPLOAD_FILES_MAX]; /* served at /upload/ */
	uint32_t nuploads;
	const char *download_dir;  /* NULL: downloads disabled */
	uint32_t download_limit;   /* 0: section 10's */
	const char *record;  /* NULL: the delivered inputs are not recorded */
	const char *disk_out; /* NULL: the disk is not saved at the stop */
	const char *prom, *disk;
} boot_options_t;

/* B:OUT, B a positive boundary count and OUT not empty. */
static bool
parse_save_at(const char *text, save_at_t *out)
{
	const char *colon = strchr(text, ':');
	char digits[24];
	size_t n;

	if (colon == NULL || colon[1] == '\0' || (n = (size_t)(colon - text)) >= sizeof digits)
		return false;
	memcpy(digits, text, n);
	digits[n] = '\0';
	out->path = colon + 1;
	return lm_parse_count(digits, &out->boundary) && out->boundary != 0;
}

/* True when path is among the files the options write so far: the images, the screen and the measurement. */
static bool
saved_already(const boot_options_t *o, const char *path)
{
	if ((o->save != NULL && strcmp(o->save, path) == 0) || (o->screen != NULL && strcmp(o->screen, path) == 0) ||
	    (o->measure != NULL && strcmp(o->measure, path) == 0) || (o->record != NULL && strcmp(o->record, path) == 0) ||
	    (o->disk_out != NULL && strcmp(o->disk_out, path) == 0))
		return true;
	for (size_t k = 0; k < o->nsaves; k++)
		if (strcmp(o->saves[k].path, path) == 0)
			return true;
	return false;
}

/*
 * At least one of --steps and --boundaries, each a positive count; every
 * option at most once; --events only under deterministic time, which
 * delivers it. --load-state starts the run from a state image instead of
 * power-on, where a log given with it continues at the image's
 * events_delivered; with --peer-pack as well the log is a continuation
 * script read from its start (lm_micro_machine_continue). --boundaries
 * counts from power-on either way, --steps from the run's start. --save-state saves the machine where the run stopped.
 * --save-state-at B:OUT, repeatable with B increasing and below
 * --boundaries (--save-state saves the stop itself), saves it at boundary
 * B on the way. --measure OUT writes the H18 count, total and by executing
 * address, and the H19 histogram at the stop. No two output files share a path.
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
		if (strcmp(name, "--peer-trace") == 0) {
			if (o->peer_trace)
				return false;
			o->peer_trace = true;
			continue;
		}
		/* Every other option takes the next argument as its value. */
		if (++i >= argc)
			return false;
		if (count != NULL) {
			if (*count != 0 || !lm_parse_count(argv[i], count) || *count == 0)
				return false;
		} else if (strcmp(name, "--screen") == 0 && o->screen == NULL) {
			if (saved_already(o, argv[i]))
				return false;
			o->screen = argv[i];
		} else if (strcmp(name, "--measure") == 0 && o->measure == NULL) {
			if (saved_already(o, argv[i]))
				return false;
			o->measure = argv[i];
		} else if (strcmp(name, "--events") == 0 && o->events == NULL) {
			o->events = argv[i];
		} else if (strcmp(name, "--peer-pack") == 0 && o->pack == NULL) {
			o->pack = argv[i];
		} else if (strcmp(name, "--upload") == 0) {
			if (o->nuploads == LM_UPLOAD_FILES_MAX) {
				fprintf(stderr, "lm boot: %s: refused: %s\n", argv[i], lm_upload_strerror(LM_UPLOAD_TOO_MANY));
				return false;
			}
			o->uploads[o->nuploads++] = argv[i];
		} else if (strcmp(name, "--download-dir") == 0 && o->download_dir == NULL) {
			o->download_dir = argv[i];
		} else if (strcmp(name, "--download-limit") == 0 && o->download_limit == 0) {
			uint64_t limit;

			if (!lm_parse_count(argv[i], &limit) || limit == 0 || limit > LM_PEER_DOWNLOAD_FILE_MAX)
				return false;
			o->download_limit = (uint32_t)limit;
		} else if (strcmp(name, "--start-time") == 0 && !o->has_start_time) {
			if (!lm_parse_start_time(argv[i], &o->start_time))
				return false;
			o->has_start_time = true;
		} else if (strcmp(name, "--save-disk") == 0 && o->disk_out == NULL) {
			if (saved_already(o, argv[i]))
				return false;
			o->disk_out = argv[i];
		} else if (strcmp(name, "--record") == 0 && o->record == NULL) {
			if (saved_already(o, argv[i]))
				return false;
			o->record = argv[i];
		} else if (strcmp(name, "--load-state") == 0 && o->load == NULL) {
			o->load = argv[i];
		} else if (strcmp(name, "--save-state") == 0 && o->save == NULL) {
			if (saved_already(o, argv[i]))
				return false;
			o->save = argv[i];
		} else if (strcmp(name, "--save-state-at") == 0 && o->nsaves < MAX_SAVES) {
			save_at_t *at = &o->saves[o->nsaves];

			if (!parse_save_at(argv[i], at) || saved_already(o, at->path) ||
			    (o->nsaves > 0 && at->boundary <= at[-1].boundary))
				return false;
			o->nsaves++;
		} else {
			return false;
		}
	}
	if (argc - i != 2 || (o->steps == 0 && o->boundaries == 0) ||
	    (o->interactive && (o->events != NULL || o->has_start_time || o->record != NULL)) ||
	    (o->pack == NULL && (o->has_start_time || o->peer_trace || o->nuploads > 0 || o->download_dir != NULL)) ||
	    (o->download_limit != 0 && o->download_dir == NULL) ||
	    (!o->interactive && (o->nuploads > 0 || o->download_dir != NULL) && !o->has_start_time) ||
	    (o->nuploads > 0 && o->has_start_time && o->start_time < LM_PEER_SECONDS_1900_TO_1970) ||
	    (o->record != NULL && o->load != NULL) ||
	    (o->nsaves > 0 && o->boundaries != 0 && o->saves[o->nsaves - 1].boundary >= o->boundaries))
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
 * The boot's clock: its machine, and the host time and virtual time at
 * its start, which interactive time follows; and the progress line's
 * state, when stderr is a terminal.
 */
typedef struct boot_clock {
	lm_micro_machine_t *vm;
	uint64_t start;
	uint64_t vtime;
	bool progress;        /* stderr is a terminal: print the progress line */
	bool shown;           /* a progress line is on the terminal */
	uint64_t shown_at;    /* the host time of the last line, or the start */
	uint64_t shown_steps; /* the machine's steps then */
} boot_clock_t;

/*
 * Delivers the host's time to the clock's machine: the virtual time at the
 * boot's start plus the host time since then (lm_cadr_advance_time).
 */
static void
deliver_host_time(const boot_clock_t *clock)
{
	lm_micro_machine_advance_time(clock->vm, clock->vtime + (monotonic_us() - clock->start));
}

/*
 * Rewrites the progress line on stderr once PROGRESS_US of host time have
 * passed since the last: the boundary the machine has reached (of the one
 * the run goes to, when there is one), its steps and the rate since the
 * last line. The run does not see it.
 */
static void
show_progress(boot_clock_t *clock, uint64_t boundary)
{
	const lm_cadr_t *m = lm_micro_machine_cadr(clock->vm);
	uint64_t now = monotonic_us();
	double rate;

	if (now - clock->shown_at < PROGRESS_US)
		return;
	rate = (double)(m->counts.steps - clock->shown_steps) / (double)(now - clock->shown_at);
	fprintf(stderr, "\rlm boot: boundary %" PRIu64, m->counts.icount + 1u);
	if (boundary != 0)
		fprintf(stderr, " of %" PRIu64, boundary);
	fprintf(stderr, ", %" PRIu64 " steps, %.1f M steps/s ", m->counts.steps, rate);
	clock->shown = true;
	clock->shown_at = now;
	clock->shown_steps = m->counts.steps;
}

/* Ends the progress line, when one is shown, so that other output starts on a line of its own. */
static void
end_progress(boot_clock_t *clock)
{
	if (clock->shown)
		fputc('\n', stderr);
	clock->shown = false;
}

/*
 * Runs vm until it has taken the *left steps (BUDGET), it stands at
 * boundary `boundary` (BOUNDARY), or it stops; *left is what remains. A
 * boundary is numbered by its record count, icount + 1; `boundary` 0
 * runs to no boundary. The run folds the record of every boundary it
 * passes into *digest (lm_cadr_run_to).
 *
 * The run goes in slices, which leave the state and the digest one run
 * would, since a slice ends at a boundary before its budget (lm_cadr_run_to).
 * Under interactive time the host owns the time's delivery: before each
 * slice of at most INTERACTIVE_SLICE steps it delivers its time. Under
 * deterministic time a slice is PROGRESS_SLICE steps. After each slice the
 * progress line is shown, when it is wanted. Every boot_run call
 * of one boot shares one clock, so the time spent between calls (saving
 * an image) arrives before the run resumes.
 */
static lm_cadr_status_t
boot_run(lm_micro_machine_t *vm, const boot_options_t *o, boot_clock_t *clock, uint64_t boundary,
         uint64_t *left, lm_cadr_record_digest_t *digest, lm_cadr_stop_t *stop)
{
	uint64_t most = o->interactive ? INTERACTIVE_SLICE : PROGRESS_SLICE;

	for (;;) {
		uint64_t slice = *left > most ? most : *left;
		uint64_t rest = slice;
		lm_cadr_status_t status;

		if (o->interactive)
			deliver_host_time(clock);
		status = lm_micro_machine_run_to(vm, boundary, &rest, digest, stop);
		*left -= slice - rest;
		if (clock->progress)
			show_progress(clock, boundary);
		if (status != LM_CADR_BUDGET || *left == 0)
			return status;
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
	FILE *measure_file = NULL;
	FILE *record = NULL;
	bool dumped = true;
	bool measure_written = true;
	bool recorded = true;
	bool record_fits = true;
	uint64_t left;
	boot_clock_t clock;
	size_t missed = 0;
	bool at_boundary = false; /* the last run stopped at a boundary: the machine stands at icount + 1 */
	bool ended = false;       /* the last run ended: BUDGET or a stop */
	lm_cadr_record_digest_t digest = LM_CADR_RECORD_DIGEST_INIT;
	/* The digest at each image written, printed after the stop. */
	struct {
		uint64_t boundary;
		lm_cadr_record_digest_t digest;
	} written[sizeof o.saves / sizeof o.saves[0]];
	size_t nwritten = 0;

	if (!parse_boot_options(argc, argv, &o)) {
		return LM_EXIT_USAGE;
	}
	vm = lm_micro_machine_power_on(o.prom, o.disk, error, sizeof error);
	/*
	 * Without the peer the log is replayed before the load, which sets its
	 * position to the image's count and refuses a log that does not fit it.
	 */
	if (vm == NULL ||
	    (o.events != NULL && o.pack == NULL && !lm_micro_machine_replay(vm, o.events, error, sizeof error)) ||
	    (o.load != NULL && !lm_micro_machine_load_state(vm, o.load, error, sizeof error))) {
		fprintf(stderr, "lm boot: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	/* Before the peer and the record, which follow the machine's time; parse_boot_options refuses a log with it. */
	if (o.interactive && !lm_micro_machine_set_interactive(vm)) {
		fprintf(stderr, "lm boot: interactive time from power-on only\n");
		lm_micro_machine_free(vm);
		return 2;
	}
	/* After the replay and the time, which the peer's attachment checks and follows. */
	if (o.pack != NULL &&
	    !lm_micro_machine_attach_peer(vm,
	                                  &(lm_micro_peer_options_t){.pack = o.pack,
	                                                             .has_start_time = o.has_start_time,
	                                                             .start_time = o.start_time,
	                                                             .uploads = o.uploads,
	                                                             .nuploads = o.nuploads,
	                                                             .download_dir = o.download_dir,
	                                                             .download_limit = o.download_limit},
	                                  error, sizeof error)) {
		fprintf(stderr, "lm boot: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	/* With the peer the log is a continuation script, read from its start after the load. */
	if (o.events != NULL && o.pack != NULL && !lm_micro_machine_continue(vm, o.events, error, sizeof error)) {
		fprintf(stderr, "lm boot: %s\n", error);
		lm_micro_machine_free(vm);
		return 2;
	}
	if (o.peer_trace)
		lm_micro_machine_trace_peer(vm, stderr);
	/*
	 * An image is created when it is saved, never over an existing file:
	 * one that exists already, or a path that cannot be looked up, is
	 * refused now rather than at its boundary. The measurement's and the
	 * record's paths are checked with them, so one that exists leaves no
	 * screen file behind.
	 */
	for (size_t k = 0; k <= o.nsaves + 3u; k++) {
		const char *path = k < o.nsaves         ? o.saves[k].path
		                   : k == o.nsaves      ? o.save
		                   : k == o.nsaves + 1u ? o.measure
		                   : k == o.nsaves + 2u ? o.record
		                                        : o.disk_out;
		struct stat st;

		if (path == NULL)
			continue;
		errno = ENOENT; /* lstat leaves errno alone when it succeeds */
		if (lstat(path, &st) == 0 || errno != ENOENT) {
			fprintf(stderr, "lm boot: %s: %s\n", path, lm_create_strerror(errno == ENOENT ? EEXIST : errno));
			lm_micro_machine_free(vm);
			return 2;
		}
	}
	/* Created before the run, so a long run never ends at a refused file. */
	if (o.screen != NULL && (screen = lm_create_private(o.screen)) == NULL) {
		fprintf(stderr, "lm boot: cannot create %s: %s\n", o.screen, lm_create_strerror(errno));
		lm_micro_machine_free(vm);
		return 2;
	}
	if (o.measure != NULL && (measure_file = lm_create_private(o.measure)) == NULL) {
		fprintf(stderr, "lm boot: cannot create %s: %s\n", o.measure, lm_create_strerror(errno));
		if (screen != NULL)
			fclose(screen);
		lm_micro_machine_free(vm);
		return 2;
	}
	/* Started after the replay and the load, so its span starts at the loaded step count. */
	if (measure_file != NULL && !lm_micro_machine_measure(vm)) {
		fprintf(stderr, "lm boot: out of memory for the measurement %s\n", o.measure);
		fclose(measure_file);
		if (screen != NULL)
			fclose(screen);
		lm_micro_machine_free(vm);
		return 2;
	}
	/* From power-on (parse_boot_options refuses a load), so its first line is the first delivery. */
	if (o.record != NULL &&
	    ((record = lm_create_private(o.record)) == NULL || !lm_micro_machine_record(vm, record))) {
		fprintf(stderr, "lm boot: cannot record to %s\n", o.record);
		if (record != NULL)
			fclose(record);
		if (measure_file != NULL)
			fclose(measure_file);
		if (screen != NULL)
			fclose(screen);
		lm_micro_machine_free(vm);
		return 2;
	}
	m = lm_micro_machine_cadr(vm);
	left = o.steps != 0 ? o.steps : UINT64_MAX;
	clock = (boot_clock_t){.vm = vm,
	                       .start = monotonic_us(),
	                       .vtime = m->counts.vtime,
	                       .progress = isatty(STDERR_FILENO) == 1,
	                       .shown_steps = m->counts.steps};
	clock.shown_at = clock.start;
	/*
	 * The images on the way, in boundary order: a run to each boundary
	 * saves the machine there, or misses the image when it passes the
	 * boundary (a loaded state beyond it, or the one the loaded state
	 * stands at, since a run steps before it stops). Once a run ends
	 * (BUDGET or a stop) every image left is missed. The run then goes on
	 * to its own stop, unless it stands there already, as it would without
	 * them.
	 */
	status = LM_CADR_BUDGET;
	for (size_t k = 0; k < o.nsaves; k++) {
		const save_at_t *at = &o.saves[k];

		if (!ended && !(at_boundary && m->counts.icount + 1u >= at->boundary)) {
			status = boot_run(vm, &o, &clock, at->boundary, &left, &digest, &stop);
			at_boundary = status == LM_CADR_BOUNDARY;
			ended = !at_boundary;
		}
		if (!at_boundary || m->counts.icount + 1u != at->boundary) {
			missed++;
			end_progress(&clock);
			fprintf(stderr, "lm boot: the run did not stand at boundary %" PRIu64 ": %s not written\n",
			        at->boundary, at->path);
			continue;
		}
		written[nwritten].boundary = at->boundary;
		written[nwritten++].digest = digest;
		if (!lm_micro_machine_save_state(vm, at->path, error, sizeof error)) {
			end_progress(&clock);
			fprintf(stderr, "lm boot: %s\n", error);
			if (record != NULL)
				fclose(record);
			if (screen != NULL)
				fclose(screen);
			if (measure_file != NULL)
				fclose(measure_file);
			lm_micro_machine_free(vm);
			return 2;
		}
	}
	if (!ended && !(at_boundary && o.boundaries != 0 && m->counts.icount + 1u >= o.boundaries))
		status = boot_run(vm, &o, &clock, o.boundaries, &left, &digest, &stop);
	end_progress(&clock);
	printf("stop %s: ", status_name(status));
	print_stop_detail(stdout, &stop);
	printf("steps %" PRIu64 "\nicount %" PRIu64 "\nvtime %" PRIu64 "\nevents %" PRIu64
	       "\ntv mode %" PRIo32 "\n",
	       m->counts.steps, m->counts.icount, m->counts.vtime, m->counts.events_delivered,
	       lm_micro_machine_tv(vm)->mode);
	/* The digests of the run, which a host replaying the same log prints alike: each image's, then the stop's. */
	for (size_t k = 0; k < nwritten; k++)
		printf("boundary %" PRIu64 " digest %016" PRIx64 " records %" PRIu64 "\n", written[k].boundary,
		       written[k].digest.value, written[k].digest.records);
	printf("digest %016" PRIx64 " records %" PRIu64 "\n", digest.value, digest.records);
	if (screen != NULL)
		dumped = lm_tv_dump(screen, lm_micro_machine_tv(vm), LM_CADR_TV_REFERENCE_HEIGHT);
	if (measure_file != NULL) {
		lm_measure_t measure = lm_micro_machine_measured(vm);

		measure_written = lm_measure_write(measure_file, &measure);
	}
	/* The run is over: no delivery writes to the record after this. */
	if (record != NULL) {
		bool clean = !ferror(record);

		recorded = fclose(record) == 0 && clean;
		record_fits = lm_micro_machine_record_fits(vm);
	}
	if ((o.save != NULL && !lm_micro_machine_save_state(vm, o.save, error, sizeof error)) ||
	    (o.disk_out != NULL && !lm_micro_machine_save_disk(vm, o.disk_out, error, sizeof error))) {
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
	if (!measure_written) {
		/* As the screen's: the partial file stays. */
		fprintf(stderr, "lm boot: write error on %s\n", o.measure);
		return 2;
	}
	if (!recorded) {
		/* As the screen's: the partial file stays. */
		fprintf(stderr, "lm boot: write error on %s\n", o.record);
		return 2;
	}
	if (!record_fits) {
		fprintf(stderr, "lm boot: %s: the record outgrew an event log and would not replay\n", o.record);
		return 2;
	}
	if (missed > 0)
		return 1;
	return status == LM_CADR_BUDGET || status == LM_CADR_BOUNDARY ? 0 : 1;
}
