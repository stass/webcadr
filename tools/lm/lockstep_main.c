/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm run`, `lm trace` and `lm compare` (docs/lockstep.md 1 and 5).
 *
 * There is one run loop (run_loop): take the record of the boundary the
 * machine stands at, hand it to the observer, stop at M, run one
 * instruction. The observer only reads the machine, so a traced or
 * compared run follows the path of the plain one. The three commands
 * differ only in their observer.
 *
 * Images, traces and logs are untrusted (section 9): images go through
 * the validating reader, the trace through the bounded stream reader of
 * lockstep.h, the log through events.h; paths come from the command line
 * only, and a message about a malformed line names the file, the line
 * number and the rule.
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "census.h"
#include "checkpoint.h"
#include "events.h"
#include "image.h"
#include "lm/decode.h"
#include "lm/devices.h"
#include "lm/load.h"
#include "lm/state_image.h"
#include "lockstep.h"
#include "lockstep_main.h"
#include "state.h"
#include "state_records.h"
#include "tv_dump.h"

enum { STATUS_OK = 0, STATUS_ENGINE = 1, STATUS_REFUSED = 2 };

/* At most 512 checkpoints: the two ends of 256 windows (section 9). */
#define MAX_CHECKPOINTS 512u

/* The frame words a divergence report shows (section 5.4). */
#define REPORT_FRAME_WORDS 64u

/* IDNT's payload follows the file header and its section header. */
#define IDNT_OFFSET (LM_STATE_IMAGE_HEADER_BYTES + LM_STATE_SECTION_HEADER_BYTES)

/* --- Inputs ---------------------------------------------------------------- */

/*
 * A loaded image: the machine, the image's fixed sections and its bytes,
 * and with --disk its base disk and the disk layer's memory.
 */
typedef struct machine {
	lm_t vm;
	lm_state_image_t image;
	lm_file_bytes_t file;
	uint64_t n;                  /* the image's boundary: icount + 1 */
	lm_file_bytes_t log_file;    /* the log's bytes, which log borrows */
	lm_event_log_t log;
	bool has_log;
	lm_disk_t base;              /* read only: writes go to the overlay */
	int base_fd;                 /* when base_open */
	bool base_open;
	uint32_t *slots;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES];
} machine_t;

/*
 * Writes the TV framebuffer to path as a P4 PBM (lm run --dump), or
 * prints why it cannot and returns false.
 */
static bool
dump_tv(const lm_t *vm, const char *path)
{
	FILE *f = fopen(path, "wb");
	bool ok;

	if (f == NULL) {
		fprintf(stderr, "lm: %s: %s\n", path, strerror(errno));
		return false;
	}
	ok = lm_tv_dump(vm, f);
	if (fclose(f) != 0)
		ok = false;
	if (!ok)
		fprintf(stderr, "lm: %s: the TV cannot be dumped: its memory is "
		    "unknown (no device record) or the write failed\n", path);
	return ok;
}

static int refuse(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Prints a refusal and returns its status. */
static int
refuse(const char *fmt, ...)
{
	va_list ap;

	fputs("lm: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	return STATUS_REFUSED;
}

/*
 * Opens a regular file for reading; O_NONBLOCK so that a FIFO cannot make
 * the open wait for a writer. Prints the problem and returns NULL.
 */
static FILE *
open_regular(const char *path)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_NONBLOCK);
	FILE *f = NULL;

	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		refuse("%s: %s", path, fd < 0 ? strerror(errno) :
		    "not a regular file");
	} else if ((f = fdopen(fd, "r")) == NULL) {
		refuse("%s: %s", path, strerror(errno));
	}
	if (f == NULL && fd >= 0)
		close(fd);
	return f;
}

/* A decimal boundary: digits only, no sign, within 64 bits. */
static bool
parse_boundary(const char *s, uint64_t *out)
{
	uint64_t v = 0;

	if (*s == '\0')
		return false;
	for (; *s != '\0'; s++) {
		if (*s < '0' || *s > '9' || v > (UINT64_MAX - 9u) / 10u)
			return false;
		v = v * 10u + (uint64_t)(*s - '0');
	}
	*out = v;
	return true;
}


/*
 * Attaches the loaded image's disk over the base image at path
 * (lm_load_disk). The disk layer gets a slot and an overlay block per
 * block of the image's disk, which the reader bounds by the largest pack,
 * so no run's writes fill the overlay. The overlay is up to 431 MB; the
 * native allocators this tool runs on (macOS, glibc) map a calloc that
 * large lazily, so only the blocks written take memory. Returns STATUS_OK or the status of the refusal, which
 * it has printed.
 */
static int
attach_disk(machine_t *m, const char *path)
{
	uint32_t blocks = m->image.ident.disk_blocks;
	lm_load_disk_error_t e;

	m->base_fd = -1;
	if (lm_image_open_quiet("lm", path, &m->base, &m->base_fd) != 0) {
		m->base_open = m->base_fd >= 0;
		return STATUS_REFUSED;
	}
	m->base_open = true;
	m->slots = calloc(blocks, sizeof *m->slots);
	m->overlay = calloc(blocks, sizeof *m->overlay);
	if (m->slots == NULL || m->overlay == NULL)
		return refuse("%s: no memory for the disk layer", path);
	e = lm_load_disk(&m->image, m->file.bytes, m->file.size,
	    &(lm_load_disk_config_t){.base = &m->base, .slots = m->slots,
	    .slot_count = blocks, .overlay = m->overlay, .capacity = blocks});
	if (e != LM_LOAD_DISK_OK)
		return refuse("%s: %s", path, lm_load_disk_strerror(e));
	return STATUS_OK;
}

/* Frees what load_machine took and detaches the disk. */
static void
release_machine(machine_t *m)
{
	lm_disk_detach();
	free(m->overlay);
	free(m->slots);
	if (m->base_open)
		close(m->base_fd);
	free(m->file.bytes);
	free(m->log_file.bytes);
}

/*
 * Reads and loads IMAGE into m, which must be deterministic, with the
 * image's disk over the base at disk_path (or none) and the log at
 * log_path (or none). Returns STATUS_OK or the status of the refusal,
 * which it has printed.
 */
static int
load_machine(machine_t *m, const char *path, const char *disk_path,
    const char *log_path)
{
	uint64_t lineno;
	const char *rule;
	int status;

	if (!lm_state_read_file(path, LM_STATE_IMAGE_MAX_BYTES, &m->file))
		return STATUS_REFUSED;
	if (!lm_load(&m->vm, m->file.bytes, m->file.size, &m->image)) {
		fprintf(stderr, "lm: %s: the image cannot be loaded\n", path);
		lm_print_stop(stderr, &m->vm);
		return STATUS_REFUSED;
	}
	if ((m->image.mach.flags & LM_STATE_FLAG_DETERMINISTIC) == 0)
		return refuse("%s: the image is not deterministic", path);
	m->n = m->image.mach.icount + 1u;
	if (disk_path != NULL &&
	    (status = attach_disk(m, disk_path)) != STATUS_OK)
		return status;
	if (log_path == NULL)
		return STATUS_OK;
	if (!lm_state_read_file(log_path, LM_EVENTS_MAX_BYTES, &m->log_file))
		return STATUS_REFUSED;
	rule = lm_event_log_parse(m->log_file.bytes, m->log_file.size, &m->log,
	    &lineno);
	if (rule != NULL) {
		fprintf(stderr, "lm: %s: line %" PRIu64 ": %s\n", log_path,
		    lineno, rule);
		return STATUS_REFUSED;
	}
	/* Provisional (section 4): a log is replayed from its start only. */
	if (m->image.mach.events_delivered != 0)
		return refuse("%s: the log does not belong to %s: the image has "
		    "delivered events, and a log is replayed only from its start",
		    log_path, path);
	m->has_log = true;
	m->vm.events = &m->log.source;
	return STATUS_OK;
}

/* --- Reports ---------------------------------------------------------------- */

/* The catalog row of a decoded instruction, handled or not. */
static const char *
row_of(const lm_op_t *op)
{
	const char *row = lm_catalog_row(op);

	return row != NULL ? row : "none";
}

static void
print_op(FILE *out, const lm_op_t *op, uint32_t pc)
{
	char text[160];

	lm_insn_format(text, sizeof text, op, pc);
	fprintf(out, "%s; row %s", text, row_of(op));
}

void
lm_print_stop(FILE *out, const lm_t *vm)
{
	const lm_stop_t *s = &vm->state.stop;

	fprintf(out, "stop %s: %s\n", lm_run_name(s->reason),
	    s->what != NULL ? s->what : "(no description)");
	if (s->trap != NULL)
		fprintf(out, "  trap %s\n", s->trap);
	fprintf(out, "  fef %011" PRIo32 " pc %" PRIo32, s->fef, s->pc);
	if (s->op.len != 0) {
		char text[160];

		lm_insn_format(text, sizeof text, &s->op, s->pc);
		fprintf(out, ": %s", text);
	}
	fputc('\n', out);
	if (s->row != NULL)
		fprintf(out, "  row %s\n", s->row);
	else if (s->op.len != 0)
		fprintf(out, "  row %s\n", row_of(&s->op));
	fprintf(out, "  address %" PRIo32 "\n", s->address);
	if (s->has_u_entry)
		fprintf(out, "  in microcode entry %" PRIo32 "\n", s->u_entry);
	if (s->has_mem)
		fprintf(out, "  memory %s at %" PRIo32 " (detail %" PRIo32 ")\n",
		    lm_mem_strerror(s->mem.status), s->mem.address,
		    s->mem.detail);
	if (s->has_mem && s->mem.status == LM_MEM_DEVICE_ERROR &&
	    lm_devices_refusal() != NULL)
		fprintf(out, "  device %s\n", lm_devices_refusal());
	for (unsigned i = 0; i < s->noperands && i < 3u; i++)
		fprintf(out, "  operand %u %011" PRIo32 "\n", i, s->operands[i]);
}

static void
print_record(FILE *out, const lm_record_t *r)
{
	fprintf(out, "I %" PRIu64 " %" PRIo32 " %" PRIo32 " %" PRIo32 " %"
	    PRIo32 " %" PRIo32 " %" PRIo32 "\n", r->count, r->upc, r->pc,
	    r->inst, r->sp, r->tos, r->fp);
}

static void
print_digest(FILE *out, uint64_t count, uint64_t digest)
{
	fprintf(out, "D %" PRIu64 " %016" PRIx64 "\n", count, digest);
}

/* --- The loop ------------------------------------------------------------- */

typedef enum seen {
	SEEN_GO,        /* run on */
	SEEN_END,       /* the observer has seen its last boundary */
	SEEN_FAILED,    /* a divergence or refusal, printed; status set */
} seen_t;

typedef struct observer {
	seen_t (*at)(void *ctx, const lm_t *vm, const lm_record_t *r);
	void *ctx;
} observer_t;

typedef enum loop_end {
	LOOP_REACHED,   /* M, or the observer's end */
	LOOP_STOPPED,   /* the engine stopped; vm->state.stop says why */
	LOOP_FAILED,    /* the observer failed */
} loop_end_t;

/* The record's own stop: a word it needs cannot be peeked (section 3). */
static void
record_fault(lm_t *vm, lm_vaddr_t va, lm_mem_status_t status)
{
	vm->state.stop = (lm_stop_t){
		.reason = LM_STOP_FAULT,
		.what = "the boundary record cannot peek a word it needs",
		.fef = vm->state.fef,
		.pc = vm->state.pc,
		.address = va,
		.has_mem = true,
		.mem = {.status = status, .address = va},
	};
}

/*
 * The one loop of section 1, from the boundary vm stands at to boundary m
 * or the observer's end. *last is the last record taken. A stop that
 * leaves the machine at a later boundary (an instruction counted, then
 * something due) still shows that boundary to the observer.
 */
static loop_end_t
run_loop(lm_t *vm, uint64_t m, const observer_t *obs, lm_record_t *last)
{
	bool stopped = false;

	for (;;) {
		lm_record_t r;
		lm_vaddr_t va;
		lm_mem_status_t status;

		/* After a counted stop the engine's report stands. */
		if (!lm_record_take(vm, &r, &va, &status)) {
			if (!stopped)
				record_fault(vm, va, status);
			return LOOP_STOPPED;
		}
		*last = r;
		switch (obs->at(obs->ctx, vm, &r)) {
		case SEEN_FAILED:
			return LOOP_FAILED;
		case SEEN_END:
			return stopped ? LOOP_STOPPED : LOOP_REACHED;
		case SEEN_GO:
			break;
		}
		/* A boundary the run stopped at is not reached: its deliveries
		 * did not happen (section 4). */
		if (stopped)
			return LOOP_STOPPED;
		if (r.count == m)
			return LOOP_REACHED;
		if (lm_run(vm, 1) != LM_STOP_BUDGET) {
			if (vm->state.icount + 1u == r.count)
				return LOOP_STOPPED;
			stopped = true;
		}
	}
}

/* --- lm run and lm trace -------------------------------------------------- */

typedef struct tracer {
	bool has_digest;
	uint64_t digest;
	bool full;
	bool write;               /* lm trace: write the trace */
	uint64_t last_d;          /* the count of the last D line written */
	bool folded;              /* a record is in the digest */
} tracer_t;

static seen_t
trace_at(void *ctx, const lm_t *vm, const lm_record_t *r)
{
	tracer_t *t = ctx;

	(void)vm;
	if (t->write && t->full)
		print_record(stdout, r);
	if (!t->has_digest)
		return SEEN_GO;
	t->digest = lm_digest_fold(t->digest, r);
	t->folded = true;
	if (t->write && r->count % LM_TRACE_INTERVAL == 0) {
		print_digest(stdout, r->count, t->digest);
		t->last_d = r->count;
	}
	return SEEN_GO;
}

typedef struct run_args {
	const char *log;
	const char *disk;    /* the image's base disk, or NULL */
	const char *dump;    /* lm run: where the TV dump goes, or NULL */
	const char *image;
	const char *m;
	bool full;
} run_args_t;

static bool
parse_run_args(int argc, char **argv, bool allow_full, run_args_t *a)
{
	int i = 0;

	*a = (run_args_t){0};
	for (; i < argc && strncmp(argv[i], "--", 2) == 0; i++) {
		if (strcmp(argv[i], "--replay") == 0 && i + 1 < argc &&
		    a->log == NULL)
			a->log = argv[++i];
		else if (strcmp(argv[i], "--disk") == 0 && i + 1 < argc &&
		    a->disk == NULL)
			a->disk = argv[++i];
		else if (!allow_full && strcmp(argv[i], "--dump") == 0 &&
		    i + 1 < argc && a->dump == NULL)
			a->dump = argv[++i];
		else if (allow_full && strcmp(argv[i], "--full") == 0 && !a->full)
			a->full = true;
		else
			return false;
	}
	if (argc - i != 2)
		return false;
	a->image = argv[i];
	a->m = argv[i + 1];
	return true;
}

static int
run_or_trace(int argc, char **argv, bool write)
{
	static machine_t m;
	run_args_t a;
	uint64_t target;
	tracer_t t = {.write = write};
	observer_t obs = {trace_at, &t};
	lm_record_t last = {0};
	loop_end_t end;
	int status;

	if (!parse_run_args(argc, argv, write, &a)) {
		fputs(write ? "usage: lm trace [--replay LOG] [--disk DISK] "
		    "[--full] IMAGE M\n" :
		    "usage: lm run [--replay LOG] [--disk DISK] [--dump FILE] "
		    "IMAGE M\n", stderr);
		return STATUS_REFUSED;
	}
	if (!parse_boundary(a.m, &target))
		return refuse("%s: M is not a decimal boundary", a.m);
	m = (machine_t){0};
	if ((status = load_machine(&m, a.image, a.disk, a.log)) != STATUS_OK)
		goto done;
	if (target <= m.n) {
		status = refuse("%s: M is not above the image's boundary",
		    a.m);
		goto done;
	}
	/* A digest covers boundaries from 1: without a seed, none from N > 1. */
	t.has_digest = m.n == 1;
	t.digest = LM_DIGEST_BASIS;
	t.full = a.full;
	if (write) {
		puts(LM_TRACE_MAGIC_LM);
		puts(t.has_digest ?
		    "# digest: FNV-1a 64 over le32 pc, sp, tos, fp per boundary" :
		    "# no digest: the run starts after boundary 1 and has no seed");
		puts("# D count digest | I count upc pc inst sp tos fp");
	}
	last.count = m.n;
	end = run_loop(&m.vm, target, &obs, &last);
	/* No D line when not even boundary N's record could be taken. */
	t.has_digest = t.has_digest && t.folded;
	if (write && t.has_digest && t.last_d != last.count)
		print_digest(stdout, last.count, t.digest);
	if (!write) {
		printf("boundary %" PRIu64 "\n", last.count);
		if (end == LOOP_STOPPED)
			lm_print_stop(stdout, &m.vm);
		if (t.has_digest)
			print_digest(stdout, last.count, t.digest);
		else
			printf("no digest: the run starts at boundary %" PRIu64
			    " and has no seed\n", m.n);
	} else if (end == LOOP_STOPPED) {
		fprintf(stderr, "lm: the run stopped at boundary %" PRIu64 "\n",
		    last.count);
		lm_print_stop(stderr, &m.vm);
	}
	status = end == LOOP_REACHED ? STATUS_OK : STATUS_ENGINE;
	if (a.dump != NULL && !dump_tv(&m.vm, a.dump) && status == STATUS_OK)
		status = STATUS_REFUSED;
done:
	release_machine(&m);
	return status;
}

int
lm_run_main(int argc, char **argv)
{
	return run_or_trace(argc, argv, false);
}

int
lm_trace_main(int argc, char **argv)
{
	return run_or_trace(argc, argv, true);
}

/* --- lm compare ------------------------------------------------------------ */

typedef struct checkpoint {
	const char *path;
	uint64_t boundary;
} checkpoint_t;

typedef struct comparer {
	machine_t *m;
	lm_trace_reader_t trace;
	const lm_state_records_t *entry_records;
	bool replay;
	int status;                /* of a failure */

	bool pending;              /* `line` is read and not yet checked */
	lm_trace_line_t line;

	bool has_digest;
	uint64_t digest;
	uint64_t seed_count;

	bool any_agreed;           /* a checked line has agreed */
	uint64_t last_agreed;      /* the count of the last line that agreed */
	uint64_t last_d_agreed;    /* the last D line that agreed, or the seed */
	uint64_t x_line;           /* an X line after a checked line, or 0 */
	bool have_prev;
	lm_record_t prev;          /* the record of the previous boundary */
	lm_q_t prev_fef;           /* its function and pc in it */
	uint32_t prev_pc;

	uint64_t skipped, checked_i, checked_d, unchecked_d, x_lines;
	uint64_t checked_above;    /* I and D lines checked above N */

	checkpoint_t *checkpoints;
	uint32_t checkpoint_count, next_checkpoint, compared;
	lm_checkpoint_result_t result;
} comparer_t;

static int
cmp_checkpoints(const void *a, const void *b)
{
	const checkpoint_t *x = a, *y = b;

	return (x->boundary > y->boundary) - (x->boundary < y->boundary);
}

static seen_t
trace_refused(comparer_t *c, const char *rule)
{
	fprintf(stderr, "lm: %s: line %" PRIu64 ": %s\n", c->trace.path,
	    c->trace.lineno, rule);
	c->status = STATUS_REFUSED;
	return SEEN_FAILED;
}

/* Reads the next line into c->line; false on a refusal, printed. */
static bool
advance(comparer_t *c)
{
	const char *rule;

	switch (lm_trace_next(&c->trace, &c->line, &rule)) {
	case LM_TRACE_LINE:
		c->pending = true;
		return true;
	case LM_TRACE_END:
		c->pending = false;
		return true;
	case LM_TRACE_REFUSED:
		break;
	}
	(void)trace_refused(c, rule);
	return false;
}

static void
print_engine_state(const lm_t *vm, uint64_t b)
{
	const lm_state_t *s = &vm->state;

	printf("engine state at %" PRIu64 ":\n", b);
	printf("  icount %" PRIu64 " vtime %" PRIu64 " next_tick %" PRIu64
	    " timer_due %" PRIu64 " events_delivered %" PRIu64 "\n", s->icount,
	    s->vtime, s->next_tick, s->timer_due, s->events_delivered);
	printf("  fef %011" PRIo32 " pc %" PRIo32 " ap %" PRIo32 " ipmark %"
	    PRIo32 " sp %" PRIo32 " sb %" PRIo32 "\n", s->fef, s->pc, s->ap,
	    s->ipmark, s->sp, s->sb);
	printf("  t %011" PRIo32 " trap_ap_level %011" PRIo32
	    " sb_request %d\n", s->t, s->trap_ap_level, s->sb_request);
	for (uint32_t i = 0; s->ap + i <= s->sp && i < REPORT_FRAME_WORDS; i++) {
		lm_q_t q;
		lm_mem_status_t st = lm_mem_peek(s->ap + i, &q);

		if (st == LM_MEM_OK)
			printf("  %08" PRIo32 ": %011" PRIo32 "\n", s->ap + i, q);
		else
			printf("  %08" PRIo32 ": (%s)\n", s->ap + i,
			    lm_mem_strerror(st));
	}
}

/*
 * The instruction dispatched at the previous boundary (section 5.4), its
 * branch targets FEF-relative as in the stop report.
 */
static void
print_located(const comparer_t *c)
{
	const lm_record_t *g = &c->prev;
	uint32_t next_pc = c->prev_pc + 1u;
	lm_q_t word;
	uint16_t next = 0;
	lm_op_t op;

	/* As lm_record_take addresses the instruction (lockstep.c). */
	if (lm_mem_peek(lm_q_pointer(c->prev_fef) + (next_pc >> 1), &word) ==
	    LM_MEM_OK)
		next = (uint16_t)((next_pc & 1u) != 0 ? word >> 16 :
		    word & 0xffffu);
	op = lm_decode((uint16_t)g->inst, next);
	printf("located instruction: boundary %" PRIu64 ", pc %" PRIo32
	    ", fef %011" PRIo32 " pc %" PRIo32 ", inst %06" PRIo32 ": ",
	    g->count, g->pc, c->prev_fef, c->prev_pc, g->inst);
	print_op(stdout, &op, c->prev_pc);
	putchar('\n');
}

static void
print_field(const char *name, uint32_t ref, uint32_t engine)
{
	if (ref != engine)
		printf("  %s: reference %" PRIo32 ", engine %" PRIo32 "\n", name,
		    ref, engine);
}

/* The divergence report of section 5.4, for the failing c->line. */
static seen_t
diverged(comparer_t *c, const lm_t *vm, const lm_record_t *r)
{
	const lm_trace_line_t *l = &c->line;
	uint64_t b = l->count;
	uint64_t g = l->kind == LM_TRACE_D ? c->last_d_agreed :
	    (c->any_agreed ? c->last_agreed : c->m->n);

	/* A D line at b may have agreed before an I line at b fails. */
	if (g >= b)
		g = b - 1u;

	printf("divergence at %s line %" PRIu64 ": %c %" PRIu64 "\n",
	    c->trace.path, c->trace.lineno, l->kind == LM_TRACE_D ? 'D' : 'I',
	    b);
	if (l->kind == LM_TRACE_D) {
		printf("  digest: reference %016" PRIx64 ", engine %016" PRIx64
		    "\n", l->digest, c->digest);
	} else {
		print_field("pc", l->record.pc, r->pc);
		print_field("inst", l->record.inst, r->inst);
		print_field("sp", l->record.sp, r->sp);
		print_field("tos", l->record.tos, r->tos);
		print_field("fp", l->record.fp, r->fp);
	}
	printf("bracket (%" PRIu64 ", %" PRIu64 "]\n", g, b);
	if (b == g + 1u && c->have_prev && c->prev.count == g)
		print_located(c);
	print_engine_state(vm, b);
	printf("reference state at %" PRIu64 ": ", b);
	if (l->kind == LM_TRACE_I)
		print_record(stdout, &l->record);
	else
		print_digest(stdout, b, l->digest);
	printf("windows line: %" PRIu64 " %" PRIu64 " diverge-%" PRIu64 "\n",
	    g == 0 ? 1u : g, b, b);
	c->status = STATUS_ENGINE;
	return SEEN_FAILED;
}

static bool
record_agrees(const lm_record_t *ref, const lm_record_t *r)
{
	return ref->pc == r->pc && ref->inst == r->inst && ref->sp == r->sp &&
	    ref->tos == r->tos && ref->fp == r->fp;
}

/* Checks c->line, whose count is the boundary r. */
static seen_t
check_line(comparer_t *c, const lm_t *vm, const lm_record_t *r)
{
	const lm_trace_line_t *l = &c->line;
	bool agrees;

	if (l->kind == LM_TRACE_X) {
		c->x_lines++;
		if (!c->replay && c->any_agreed && c->x_line == 0)
			c->x_line = c->trace.lineno;
		return SEEN_GO;
	}
	if (l->kind == LM_TRACE_D && !c->has_digest) {
		c->unchecked_d++;
		return SEEN_GO;
	}
	if (c->x_line != 0) {
		fprintf(stderr, "lm: %s: line %" PRIu64 ": the reference took an "
		    "input between checked lines and no log is replayed\n",
		    c->trace.path, c->x_line);
		c->status = STATUS_REFUSED;
		return SEEN_FAILED;
	}
	agrees = l->kind == LM_TRACE_I ? record_agrees(&l->record, r) :
	    l->digest == c->digest;
	if (!agrees && l->count == c->m->n)
		return trace_refused(c, "the first record does not match the "
		    "image");
	if (!agrees)
		return diverged(c, vm, r);
	if (l->kind == LM_TRACE_I) {
		c->checked_i++;
	} else {
		c->checked_d++;
		c->last_d_agreed = l->count;
	}
	if (l->count > c->m->n)
		c->checked_above++;
	c->any_agreed = true;
	c->last_agreed = l->count;
	return SEEN_GO;
}

/* Reads a checkpoint whole, with its records; false when refused. */
static bool
read_checkpoint(const comparer_t *c, const char *path, lm_file_bytes_t *f,
    lm_state_image_t *img, lm_state_records_t *rec)
{
	lm_state_sink_t sink = lm_state_records_sink(rec);
	lm_state_error_t e;

	if (!lm_state_read_file(path, LM_STATE_IMAGE_MAX_BYTES, f))
		return false;
	e = lm_state_image_read(f->bytes, f->size, img, rec ? &sink : NULL);
	if (e != LM_STATE_OK) {
		fprintf(stderr, "lm: %s: %s\n", path, rec != NULL &&
		    rec->out_of_memory ? "out of memory" : lm_state_strerror(e));
		return false;
	}
	if ((img->mach.flags & LM_STATE_FLAG_DETERMINISTIC) == 0) {
		fprintf(stderr, "lm: %s: the image is not deterministic\n", path);
		return false;
	}
	if (memcmp(f->bytes + IDNT_OFFSET, c->m->file.bytes + IDNT_OFFSET,
	    LM_STATE_IDNT_BYTES) != 0) {
		fprintf(stderr, "lm: %s: its IDNT differs from the image's\n",
		    path);
		return false;
	}
	return true;
}

static seen_t
compare_checkpoint(comparer_t *c, const lm_t *vm, const checkpoint_t *k)
{
	lm_file_bytes_t f = {0};
	lm_state_image_t img;
	lm_state_records_t rec = {0};
	lm_checkpoint_result_t *res = &c->result;
	seen_t seen = SEEN_FAILED;

	c->status = STATUS_REFUSED;
	if (!read_checkpoint(c, k->path, &f, &img, &rec))
		goto done;
	if (img.mach.icount + 1u != k->boundary) {
		fprintf(stderr, "lm: %s: the image changed during the run\n",
		    k->path);
		goto done;
	}
	lm_checkpoint_compare(vm, &c->m->image, c->entry_records, &img, &rec,
	    res);
	if (res->refused != NULL) {
		fprintf(stderr, "lm: %s: %s\n", k->path, res->refused);
		goto done;
	}
	c->compared++;
	if (res->differences == 0) {
		seen = SEEN_GO;
		goto done;
	}
	printf("checkpoint %s at boundary %" PRIu64 " differs in %" PRIu64
	    " locations; the first %" PRIu32 ":\n", k->path, k->boundary,
	    res->differences, res->shown_count);
	for (uint32_t i = 0; i < res->shown_count; i++)
		lm_checkpoint_print_diff(stdout, &res->shown[i]);
	c->status = STATUS_ENGINE;
done:
	lm_state_records_free(&rec);
	free(f.bytes);
	return seen;
}

/* The comparer's observer: the lines and the checkpoint of boundary r. */
static seen_t
compare_at(void *ctx, const lm_t *vm, const lm_record_t *r)
{
	comparer_t *c = ctx;

	if (c->has_digest)
		c->digest = lm_digest_fold(c->digest, r);
	while (c->pending && c->line.count == r->count) {
		if (check_line(c, vm, r) == SEEN_FAILED)
			return SEEN_FAILED;
		if (!advance(c))
			return SEEN_FAILED;
	}
	if (c->next_checkpoint < c->checkpoint_count &&
	    c->checkpoints[c->next_checkpoint].boundary == r->count) {
		if (compare_checkpoint(c, vm,
		    &c->checkpoints[c->next_checkpoint++]) == SEEN_FAILED)
			return SEEN_FAILED;
	}
	c->have_prev = true;
	c->prev = *r;
	c->prev_fef = vm->state.fef;
	c->prev_pc = vm->state.pc;
	return c->pending ? SEEN_GO : SEEN_END;
}

/*
 * Before the run: the checkpoints, each read and checked once (IDNT, a
 * boundary above N, no two at one boundary) and kept by path and
 * boundary; each is read again when the engine reaches it.
 */
static int
prepare_checkpoints(comparer_t *c, char **paths, uint32_t count)
{
	if (count > MAX_CHECKPOINTS)
		return refuse("more than %u checkpoints", MAX_CHECKPOINTS);
	c->checkpoints = calloc(count > 0 ? count : 1u, sizeof *c->checkpoints);
	if (c->checkpoints == NULL)
		return refuse("out of memory");
	for (uint32_t i = 0; i < count; i++) {
		lm_file_bytes_t f = {0};
		lm_state_image_t img;
		bool ok = read_checkpoint(c, paths[i], &f, &img, NULL);

		free(f.bytes);
		if (!ok)
			return STATUS_REFUSED;
		c->checkpoints[i] = (checkpoint_t){paths[i], img.mach.icount + 1u};
		if (c->checkpoints[i].boundary <= c->m->n)
			return refuse("%s: the checkpoint is not above the image's "
			    "boundary", paths[i]);
	}
	c->checkpoint_count = count;
	qsort(c->checkpoints, count, sizeof *c->checkpoints, cmp_checkpoints);
	for (uint32_t i = 1; i < count; i++)
		if (c->checkpoints[i].boundary == c->checkpoints[i - 1].boundary)
			return refuse("%s: another checkpoint stands at its "
			    "boundary: %s", c->checkpoints[i].path,
			    c->checkpoints[i - 1].path);
	return STATUS_OK;
}

/*
 * Before the run: skips the lines below N, taking the D line at N - 1 as
 * the seed, and leaves the first line at or above N pending.
 */
static int
skip_to_image(comparer_t *c)
{
	uint64_t n = c->m->n;

	c->has_digest = n == 1;
	c->digest = LM_DIGEST_BASIS;
	c->seed_count = 0;
	for (;;) {
		if (!advance(c))
			return STATUS_REFUSED;
		if (!c->pending || c->line.count >= n)
			break;
		c->skipped++;
		/* The adapter numbers boundaries from 1: no D 0 seeds. */
		if (c->line.kind == LM_TRACE_D && n > 1 &&
		    c->line.count == n - 1u) {
			c->has_digest = true;
			c->digest = c->line.digest;
			c->seed_count = c->line.count;
		}
	}
	c->last_d_agreed = c->seed_count;
	if (!c->pending)
		return refuse("%s: the trace's last line is not above the image's "
		    "boundary", c->trace.path);
	return STATUS_OK;
}

static void
print_summary(const comparer_t *c, const lm_record_t *last)
{
	printf("agree: boundaries %" PRIu64 " to %" PRIu64 ", %" PRIu64
	    " instructions\n", c->m->n, last->count, last->count - c->m->n);
	printf("lines checked: I %" PRIu64 ", D %" PRIu64 "; D unchecked %"
	    PRIu64 "; X %" PRIu64 "; skipped below the image %" PRIu64 "\n",
	    c->checked_i, c->checked_d, c->unchecked_d, c->x_lines, c->skipped);
	if (c->has_digest)
		printf("digests checked, from %s\n", c->m->n == 1 ?
		    "the offset basis" : "the seed");
	else
		printf("digests not checked: no seed\n");
	printf("checkpoints compared: %" PRIu32 "\n", c->compared);
	lm_checkpoint_print_absorbed(stdout, &c->result);
}

int
lm_compare_main(int argc, char **argv)
{
	static machine_t m;
	static comparer_t c;
	lm_state_records_t entry_records = {0};
	lm_state_sink_t sink = lm_state_records_sink(&entry_records);
	lm_state_image_t scratch;
	const char *log = NULL;
	observer_t obs = {compare_at, &c};
	lm_record_t last = {0};
	loop_end_t end;
	int status, i = 0;

	if (argc >= 2 && strcmp(argv[0], "--replay") == 0) {
		log = argv[1];
		i = 2;
	}
	if (argc - i < 2) {
		fputs("usage: lm compare [--replay LOG] TRACE IMAGE "
		    "[CHECKPOINT...]\n", stderr);
		return STATUS_REFUSED;
	}
	m = (machine_t){0};
	c = (comparer_t){.m = &m, .replay = log != NULL,
	    .entry_records = &entry_records};
	c.trace.path = argv[i];
	if ((status = load_machine(&m, argv[i + 1], NULL, log)) != STATUS_OK)
		goto done;
	/* The entry's records: the engine's present frames and disk blocks. */
	if (lm_state_image_read(m.file.bytes, m.file.size, &scratch, &sink) !=
	    LM_STATE_OK) {
		status = refuse("%s: out of memory", argv[i + 1]);
		goto done;
	}
	if ((status = prepare_checkpoints(&c, argv + i + 2,
	    (uint32_t)(argc - i - 2))) != STATUS_OK)
		goto done;
	if ((c.trace.f = open_regular(c.trace.path)) == NULL) {
		status = STATUS_REFUSED;
		goto done;
	}
	if ((status = skip_to_image(&c)) != STATUS_OK)
		goto done;
	last.count = m.n;
	end = run_loop(&m.vm, UINT64_MAX, &obs, &last);
	if (end == LOOP_FAILED) {
		status = c.status;
	} else if (end == LOOP_STOPPED) {
		printf("stopped at boundary %" PRIu64 "\n", last.count);
		lm_print_stop(stdout, &m.vm);
		status = STATUS_ENGINE;
	} else if (last.count <= m.n) {
		status = refuse("%s: the trace's last line is not above the "
		    "image's boundary", c.trace.path);
	} else if (c.next_checkpoint < c.checkpoint_count) {
		status = refuse("%s: the checkpoint is above the trace's last "
		    "line", c.checkpoints[c.next_checkpoint].path);
	} else if (c.checked_above == 0 && c.compared == 0) {
		fprintf(stderr, "lm: %s: nothing was checked: %" PRIu64 " lines "
		    "skipped below the image, %" PRIu64 " D lines unchecked "
		    "without a seed\n", c.trace.path, c.skipped, c.unchecked_d);
		status = STATUS_REFUSED;
	} else {
		print_summary(&c, &last);
		status = STATUS_OK;
	}
done:
	if (c.trace.f != NULL)
		fclose(c.trace.f);
	free(c.checkpoints);
	lm_state_records_free(&entry_records);
	release_machine(&m);
	return status;
}
