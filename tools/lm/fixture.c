/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * `lm fixture ENTRY EXIT FRAMES TRACE DIR` cuts one fixture out of a
 * window's two exports (docs/fixtures.md section 6). It validates
 * everything before it writes, in the order of the section's table, and
 * refuses with the first problem found. The frame set is fixture_set.c's;
 * the image reading and writing are the core's (lm/state_image.h). All
 * four inputs are untrusted: images go through the validating reader, and
 * the touch report and the trace are parsed with bounded lines and fields
 * and only the line kinds docs/reference.md defines.
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fixture.h"
#include "fixture_set.h"
#include "lm/state_image.h"
#include "state.h"
#include "state_records.h"

/* The longest window, M - N (docs/fixtures.md section 9). */
#define MAX_WINDOW 1000u

/* A trace line is at most 128 bytes before its LF (section 6). */
#define TRACE_LINE_BYTES 128u

/* Header lines kept for trace.txt; the adapter writes a handful. */
#define MAX_HEADER_LINES 64u

/* A touch report line holds at most "window " and two 20-digit counts. */
#define REPORT_LINE_BYTES 64u

static const char trace_magic[] = "# usim adapter trace 2";
static const char report_magic[] = "# usim adapter frames 1";

/* One boundary's I record (docs/reference.md, Trace file). */
typedef struct record {
	uint64_t count;
	uint32_t pc, sp, tos, fp;
} record_t;

/* An export read and validated, with its frames. */
typedef struct export {
	const char *path;
	lm_file_bytes_t file;
	lm_state_image_t image;
	lm_state_records_t records;
	lm_fixture_view_t view;
} export_t;

/* The touch report: its window and the frames of T. */
typedef struct report {
	uint64_t n, m;
	uint32_t *frames;
	uint32_t count;
} report_t;

/* trace.txt as it is built: the header lines, then records N to M. */
typedef struct text {
	char *bytes;
	size_t size, capacity;
} text_t;

static bool
fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static bool
fail(const char *fmt, ...)
{
	va_list ap;

	fputs("lm: fixture: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	return false;
}

static bool
append(text_t *t, const char *line, size_t n)
{
	if (t->capacity - t->size < n + 1) {
		size_t want = (t->size + n + 1) * 2;
		char *p = realloc(t->bytes, want);

		if (p == NULL)
			return fail("out of memory");
		t->bytes = p;
		t->capacity = want;
	}
	memcpy(t->bytes + t->size, line, n);
	t->bytes[t->size + n] = '\n';
	t->size += n + 1;
	return true;
}

/*
 * Parses the decimal (base 10) or octal (base 8) number of at most `limit`
 * at *p, which must be followed by `end`: a space, which *p moves past,
 * or the end of the line ('\0').
 */
static bool
number(const char **p, unsigned base, uint64_t limit, char end,
    uint64_t *out)
{
	const char *s = *p;
	uint64_t v = 0;

	if (*s < '0' || *s >= (char)('0' + base))
		return false;
	for (; *s >= '0' && *s < (char)('0' + base); s++) {
		unsigned d = (unsigned)(*s - '0');

		if (v > (limit - d) / base)
			return false;
		v = v * base + d;
	}
	if (*s != end)
		return false;
	*p = end == ' ' ? s + 1 : s;
	*out = v;
	return true;
}

static bool
number32(const char **p, unsigned base, char end, uint32_t *out)
{
	uint64_t v;

	if (!number(p, base, UINT32_MAX, end, &v))
		return false;
	*out = (uint32_t)v;
	return true;
}

/*
 * Opens a regular file for reading; O_NONBLOCK so that a FIFO cannot make
 * the open wait for a writer.
 */
static FILE *
open_regular(const char *path)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_NONBLOCK);
	FILE *f;

	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		fail("%s: %s", path, fd < 0 ? strerror(errno) :
		    "not a regular file");
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	if ((f = fdopen(fd, "r")) == NULL) {
		fail("%s: %s", path, strerror(errno));
		close(fd);
	}
	return f;
}

/*
 * Reads one LF-terminated line of at most `max` printable ASCII bytes into
 * buf, which holds max + 1.
 */
typedef enum line_result { LINE_OK, LINE_EOF, LINE_BAD } line_result_t;

static line_result_t
read_line(FILE *f, char *buf, size_t max)
{
	size_t n = 0;
	int c;

	while ((c = getc(f)) != EOF && c != '\n') {
		if (n == max || c < ' ' || c > '~')
			return LINE_BAD;
		buf[n++] = (char)c;
	}
	buf[n] = '\0';
	if (c == EOF)
		return n == 0 && !ferror(f) ? LINE_EOF : LINE_BAD;
	return LINE_OK;
}

/* --- Exports ------------------------------------------------------------ */

static bool
read_export(export_t *e)
{
	lm_state_sink_t sink = lm_state_records_sink(&e->records);
	lm_state_error_t err;

	if (!lm_state_read_file(e->path, LM_STATE_IMAGE_MAX_BYTES, &e->file))
		return false;
	err = lm_state_image_read(e->file.bytes, e->file.size, &e->image,
	    &sink);
	if (err != LM_STATE_OK)
		return fail("%s: %s", e->path, e->records.out_of_memory ?
		    "out of memory" : lm_state_strerror(err));
	if ((e->image.mach.flags & LM_STATE_FLAG_DETERMINISTIC) == 0)
		return fail("%s: time is not deterministic", e->path);
	if (lm_state_image_partial(&e->image))
		return fail("%s: the image is partial", e->path);
	return true;
}

/* The IDNT payload follows the header and IDNT's section header. */
#define IDNT_OFFSET (LM_STATE_IMAGE_HEADER_BYTES + LM_STATE_SECTION_HEADER_BYTES)

static bool
same_identity(const export_t *a, const export_t *b)
{
	/* The reader checked both framings, so IDNT is where it must be. */
	if (memcmp(a->file.bytes + IDNT_OFFSET, b->file.bytes + IDNT_OFFSET,
	    LM_STATE_IDNT_BYTES) != 0)
		return fail("the images' identities differ");
	if (a->image.write_generation != b->image.write_generation)
		return fail("the images' disk write generations differ");
	if (a->image.configured_frames != b->image.configured_frames)
		return fail("the images' configured memory differs");
	return true;
}

/* --- Touch report -------------------------------------------------------- */

/*
 * The report of docs/reference.md, Fixture windows: the header, `window N
 * M`, then frame numbers, increasing and below the configured frames.
 */
static bool
read_report(const char *path, uint32_t configured, report_t *r)
{
	char line[REPORT_LINE_BYTES + 1];
	const char *p = line + 7;   /* past "window " */
	FILE *f = open_regular(path);
	uint32_t capacity = 0;
	bool ok = false;

	if (f == NULL)
		return false;
	if (read_line(f, line, REPORT_LINE_BYTES) != LINE_OK ||
	    strcmp(line, report_magic) != 0) {
		fail("%s: the header is not \"%s\"", path, report_magic);
		goto done;
	}
	if (read_line(f, line, REPORT_LINE_BYTES) != LINE_OK ||
	    strncmp(line, "window ", 7) != 0 ||
	    !number(&p, 10, UINT64_MAX, ' ', &r->n) ||
	    !number(&p, 10, UINT64_MAX, '\0', &r->m)) {
		fail("%s: line 2 is not \"window N M\"", path);
		goto done;
	}
	for (uint64_t lineno = 3;; lineno++) {
		line_result_t got = read_line(f, line, REPORT_LINE_BYTES);
		uint32_t frame;

		if (got == LINE_EOF)
			break;
		p = line;
		if (got != LINE_OK || !number32(&p, 10, '\0', &frame)) {
			fail("%s: line %" PRIu64 " is not a frame number", path,
			    lineno);
			goto done;
		}
		if (frame >= configured) {
			fail("%s: frame %" PRIu32 " is not below the %" PRIu32
			    " configured", path, frame, configured);
			goto done;
		}
		if (r->count > 0 && frame <= r->frames[r->count - 1]) {
			fail("%s: frame %" PRIu32 " does not increase", path,
			    frame);
			goto done;
		}
		/* Increasing and below configured: at most configured lines. */
		if (r->count == capacity) {
			uint32_t want = capacity ? capacity * 2 : 64;
			uint32_t *grown = realloc(r->frames,
			    (size_t)want * sizeof *grown);

			if (grown == NULL) {
				fail("out of memory");
				goto done;
			}
			r->frames = grown;
			capacity = want;
		}
		r->frames[r->count++] = frame;
	}
	ok = true;
done:
	fclose(f);
	return ok;
}

/* --- Trace ---------------------------------------------------------------- */

static bool
parse_record(const char *line, record_t *rec)
{
	const char *p = line + 2;
	uint32_t upc, inst;

	return number(&p, 10, UINT64_MAX, ' ', &rec->count) &&
	    number32(&p, 8, ' ', &upc) && number32(&p, 8, ' ', &rec->pc) &&
	    number32(&p, 8, ' ', &inst) && inst <= 0xffffu &&
	    number32(&p, 8, ' ', &rec->sp) && number32(&p, 8, ' ', &rec->tos) &&
	    number32(&p, 8, '\0', &rec->fp);
}

static bool
parse_digest(const char *line)
{
	const char *p = line + 2;
	uint64_t count;
	size_t n;

	if (!number(&p, 10, UINT64_MAX, ' ', &count))
		return false;
	n = strspn(p, "0123456789abcdef");
	return n == 16 && p[n] == '\0';
}

static const char *
event_kind(const char *line)
{
	static const char *const kinds[] = {"disk", "device", "tick", "timer",
	    "input", "pending"};
	const char *p = line + 2;
	uint64_t count;

	if (!number(&p, 10, UINT64_MAX, ' ', &count))
		return NULL;
	for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++)
		if (strcmp(p, kinds[i]) == 0)
			return kinds[i];
	return NULL;
}

/*
 * Reads the trace to record M: keeps the header lines and records N to M
 * in *out and the two records in *first and *last, and the stack range of
 * records N to M in w. A line of a kind the trace does not define, a bad
 * field, a gap in the records or an X line between I N and I M refuses.
 */
static bool
read_trace(const char *path, const report_t *r, text_t *out, record_t *first,
    record_t *last, lm_fixture_window_t *w)
{
	char line[TRACE_LINE_BYTES + 1];
	FILE *f = open_regular(path);
	uint64_t lineno = 0, next = r->n;
	uint32_t headers = 0;
	bool header = true, ok = false;

	if (f == NULL)
		return false;
	w->stack_low = UINT32_MAX;
	w->stack_high = 0;
	for (;;) {
		line_result_t got = read_line(f, line, TRACE_LINE_BYTES);
		bool inside = next > r->n;
		record_t rec;
		const char *kind;

		lineno++;
		if (got == LINE_EOF) {
			fail("%s: the trace ends before record %" PRIu64, path,
			    next);
			goto done;
		}
		if (got == LINE_BAD) {
			fail("%s: line %" PRIu64 " is not an LF-terminated line "
			    "of at most %u printable bytes", path, lineno,
			    TRACE_LINE_BYTES);
			goto done;
		}
		if (lineno == 1 && strcmp(line, trace_magic) != 0) {
			fail("%s: the header is not \"%s\"", path, trace_magic);
			goto done;
		}
		if (line[0] == '#' && header) {
			if (++headers > MAX_HEADER_LINES) {
				fail("%s: more than %u header lines", path,
				    MAX_HEADER_LINES);
				goto done;
			}
			if (!append(out, line, strlen(line)))
				goto done;
			continue;
		}
		header = false;
		if (strncmp(line, "D ", 2) == 0 && parse_digest(line))
			continue;
		if (strncmp(line, "X ", 2) == 0 &&
		    (kind = event_kind(line)) != NULL) {
			if (inside) {
				fail("%s: line %" PRIu64 ": an X %s event inside "
				    "the window", path, lineno, kind);
				goto done;
			}
			continue;
		}
		if (strncmp(line, "I ", 2) != 0 || !parse_record(line, &rec)) {
			fail("%s: line %" PRIu64 " is not a trace line", path,
			    lineno);
			goto done;
		}
		if (!inside && rec.count < r->n)
			continue;
		if (rec.count != next) {
			fail("%s: line %" PRIu64 ": record %" PRIu64 " where %"
			    PRIu64 " is due", path, lineno, rec.count, next);
			goto done;
		}
		if (!append(out, line, strlen(line)))
			goto done;
		if (rec.fp < w->stack_low)
			w->stack_low = rec.fp;
		if (rec.sp > w->stack_high)
			w->stack_high = rec.sp;
		if (rec.count == r->n)
			*first = rec;
		if (rec.count == r->m) {
			*last = rec;
			ok = true;
			goto done;
		}
		next++;
	}
done:
	fclose(f);
	return ok;
}

/*
 * A record agrees with its image: pc, sp and frame pointer, and tos is
 * the word at sp through the image's page hash table.
 */
static bool
record_matches(const record_t *rec, const export_t *e)
{
	const lm_state_mach_t *m = &e->image.mach;
	/* The reader bounds pc, so the byte address cannot wrap. */
	uint32_t pc = 4u * lm_q_pointer(m->fef) + 2u * m->pc;
	uint32_t paddr;

	if (rec->pc != pc)
		return fail("record %" PRIu64 ": pc %" PRIo32 ", %s has %" PRIo32,
		    rec->count, rec->pc, e->path, pc);
	if (rec->sp != m->sp)
		return fail("record %" PRIu64 ": sp %" PRIo32 ", %s has %" PRIo32,
		    rec->count, rec->sp, e->path, m->sp);
	if (rec->fp != m->ap)
		return fail("record %" PRIu64 ": fp %" PRIo32 ", %s has %" PRIo32,
		    rec->count, rec->fp, e->path, m->ap);
	if (!lm_fixture_translate(&e->view, m->sp, &paddr))
		return fail("record %" PRIu64 ": the page of sp %" PRIo32
		    " has no frame in %s", rec->count, m->sp, e->path);
	if (rec->tos != lm_fixture_word(&e->view, paddr))
		return fail("record %" PRIu64 ": tos %" PRIo32 ", %s has %" PRIo32,
		    rec->count, rec->tos, e->path,
		    lm_fixture_word(&e->view, paddr));
	return true;
}

/* --- Output ------------------------------------------------------------- */

/* Where the writer gets the frames of F from one export. */
typedef struct partial_source {
	const lm_fixture_view_t *view;
	const lm_fixture_set_t *set;
} partial_source_t;

static bool
partial_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	const partial_source_t *s = ctx;

	if (index >= s->set->count)
		return false;
	*frame = s->set->frames[index];
	for (uint32_t i = 0; i < LM_STATE_FRAME_WORDS; i++)
		words[i] = lm_fixture_word(s->view,
		    *frame * LM_STATE_FRAME_WORDS + i);
	return true;
}

static bool
no_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	(void)ctx, (void)index, (void)block, (void)bytes;
	return false;
}

/*
 * Writes `name` in dir: the export's fixed sections unchanged but for the
 * partial flag, the frames of F, and DISK with its identifier and write
 * generation and no block records.
 */
static bool
write_partial(const char *dir, const char *name, const export_t *e,
    const lm_fixture_set_t *set)
{
	lm_state_image_t image = e->image;
	partial_source_t ctx = {&e->view, set};
	lm_state_source_t source = {partial_frame, no_block, &ctx};
	uint8_t *out;
	size_t size = 0, cap;
	char path[PATH_MAX];
	lm_state_error_t err;
	bool ok;

	image.mach.flags |= LM_STATE_FLAG_PARTIAL;
	image.frames_recorded = set->count;
	image.blocks_recorded = 0;
	cap = (size_t)lm_state_image_size(&image);
	if ((out = malloc(cap)) == NULL)
		return fail("out of memory");
	err = lm_state_image_write(&image, &source, out, cap, &size);
	if (err != LM_STATE_OK) {
		free(out);
		return fail("%s: %s", name, lm_state_strerror(err));
	}
	ok = (size_t)snprintf(path, sizeof path, "%s/%s", dir, name) <
	    sizeof path && lm_state_write_file(path, out, size);
	free(out);
	return ok;
}

static void
remove_partial_dir(const char *dir)
{
	static const char *const names[] = {"entry.lmstate", "exit.lmstate",
	    "trace.txt"};
	char path[PATH_MAX];

	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
		if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, names[i]) <
		    sizeof path)
			unlink(path);
	rmdir(dir);
}

/*
 * Writes the three files into a new owner-only directory beside dir
 * (mkdtemp creates it 0700) and renames it to dir when all are complete.
 * dir must not exist. A failed write leaves nothing; a process killed
 * while writing leaves the temporary directory. Between the check and the
 * rename another process could create dir empty, which rename replaces.
 */
static bool
write_fixture(const char *dir, const export_t *entry, const export_t *leave,
    const lm_fixture_set_t *set, const text_t *trace)
{
	char tmp[PATH_MAX], path[PATH_MAX];
	struct stat st;

	if (lstat(dir, &st) == 0 || errno != ENOENT)
		return fail("%s: exists or cannot be checked", dir);
	if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", dir) >= sizeof tmp ||
	    (size_t)snprintf(path, sizeof path, "%s/trace.txt", tmp) >=
	    sizeof path)
		return fail("%s: path too long", dir);
	if (mkdtemp(tmp) == NULL)
		return fail("%s: %s", dir, strerror(errno));
	snprintf(path, sizeof path, "%s/trace.txt", tmp);
	if (write_partial(tmp, "entry.lmstate", entry, set) &&
	    write_partial(tmp, "exit.lmstate", leave, set) &&
	    lm_state_write_file(path, (const uint8_t *)trace->bytes,
	    trace->size)) {
		if (rename(tmp, dir) == 0)
			return true;
		fail("%s: %s", dir, strerror(errno));
	}
	remove_partial_dir(tmp);
	return false;
}

/* --- The command ---------------------------------------------------------- */

static bool
build(export_t ex[2], const char *frames_path, const char *trace_path,
    const char *dir)
{
	report_t report = {0};
	text_t trace = {0};
	record_t first = {0}, last = {0};
	lm_fixture_window_t w = {0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	bool ok = false;

	if (!read_export(&ex[0]) || !read_export(&ex[1]) ||
	    !same_identity(&ex[0], &ex[1]) ||
	    !read_report(frames_path, ex[0].image.configured_frames, &report))
		goto done;
	if (report.n < 1 || report.m <= report.n ||
	    report.m - report.n > MAX_WINDOW) {
		fail("window %" PRIu64 " to %" PRIu64 " is not 1 to %u "
		    "instructions long", report.n, report.m, MAX_WINDOW);
		goto done;
	}
	if (ex[0].image.mach.icount != report.n - 1 ||
	    ex[1].image.mach.icount != report.m - 1) {
		fail("instructions completed are %" PRIu64 " and %" PRIu64
		    ", not %" PRIu64 " and %" PRIu64, ex[0].image.mach.icount,
		    ex[1].image.mach.icount, report.n - 1, report.m - 1);
		goto done;
	}
	if (!read_trace(trace_path, &report, &trace, &first, &last, &w))
		goto done;
	for (int i = 0; i < 2; i++) {
		if (!lm_fixture_view(&ex[i].view, &ex[i].image, &ex[i].records,
		    &why)) {
			fail("%s: %s", ex[i].path, why.text);
			goto done;
		}
	}
	if (!record_matches(&first, &ex[0]) || !record_matches(&last, &ex[1]))
		goto done;
	w.touched = report.frames;
	w.touched_count = report.count;
	if (!lm_fixture_frame_set((const lm_fixture_view_t *const[2]){
	    &ex[0].view, &ex[1].view}, &w, &set, &why)) {
		fail("%s", why.text);
		goto done;
	}
	ok = write_fixture(dir, &ex[0], &ex[1], &set, &trace);
done:
	free(report.frames);
	free(trace.bytes);
	return ok;
}

int
lm_fixture_main(const char *entry, const char *exit_path, const char *frames,
    const char *trace, const char *dir)
{
	export_t ex[2] = {{.path = entry}, {.path = exit_path}};
	bool ok = build(ex, frames, trace, dir);

	for (int i = 0; i < 2; i++) {
		lm_state_records_free(&ex[i].records);
		free(ex[i].file.bytes);
	}
	return ok ? 0 : 1;
}
