/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The micro record (tools/lm/micro_record.c): the sample of a hand-built
 * machine, the writer's lines and digests, the reader's refusals and the
 * comparison. The words are made up, not microinstructions of any
 * microload.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm_test.h"
#include "../../tools/lm/micro_record.h"

#define HEADER "# usim micro record 1\n"

/* The window that tests/tools/test_micro_record.rb digests with the Ruby reader. */
#define WINDOW_0 "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n"
#define WINDOW_1 "S 1 0 1 45 31 200000000450247 0 0 0 0 0 0 0 0 0 0 0\n"
#define WINDOW_2                                                                               \
	"S 2 1 45 46 25 7777777777777777 7777 37777777777 1 2 3 25000000123 1777 5 37 777777 "    \
	"5000000000\n"
static const uint64_t window_digest[3] = {
    UINT64_C(0x0a8afa1a42dbc2d7), UINT64_C(0xc9ffb4694be8dd36), UINT64_C(0x374ba55eb5f92589)};

/* fmemopen() may refuse an empty buffer; an empty temporary file does not. */
static FILE *
text_stream(const char *text)
{
	return text[0] == '\0' ? tmpfile() : fmemopen((void *)(uintptr_t)text, strlen(text), "r");
}

/* The S, D and E lines of text, in order; *count of them. */
static int
read_all(const char *text, lm_micro_entry_t *entries, int max, char *error, size_t size)
{
	lm_micro_reader_t r;
	FILE *f = text_stream(text);
	int n = 0, got = 0;

	error[0] = '\0';
	if (f == NULL)
		return -1;
	if (lm_micro_reader_open(&r, f)) {
		while (n < max && (got = lm_micro_reader_next(&r, &entries[n])) == 1)
			n++;
	} else {
		got = -1;
	}
	snprintf(error, size, "%s", r.error);
	fclose(f);
	return got < 0 ? -1 : n;
}

static bool
refused(const char *text)
{
	lm_micro_entry_t e[8];
	char error[160];

	return read_all(text, e, 8, error, sizeof error) < 0 && error[0] != '\0';
}

/* The writer's output for lines, a window and an interval. */
static char *
write_window(const lm_micro_line_t *lines, int count, uint64_t start, uint64_t steps,
             uint64_t every, bool *done)
{
	char *text = NULL;
	size_t size = 0;
	FILE *f = open_memstream(&text, &size);
	lm_micro_writer_t w;

	*done = false;
	if (f == NULL)
		return NULL;
	lm_micro_writer_start(&w, f, start, steps, every);
	for (int i = 0; i < count && !lm_micro_writer_done(&w); i++)
		lm_micro_writer_step(&w, &lines[i]);
	*done = lm_micro_writer_done(&w);
	lm_micro_writer_end_run(&w);
	fclose(f);
	return text;
}

static lm_micro_line_t
line_at(uint64_t step)
{
	lm_micro_line_t l = {{0}};

	l.field[LM_MICRO_STEP] = step;
	l.field[LM_MICRO_UPC] = step;
	l.field[LM_MICRO_Q] = step * 3u;
	return l;
}

LM_TEST(micro_sample_joins_the_machine_and_the_executed_step)
{
	static _Alignas(16) unsigned char storage[1u << 20];
	lm_cadr_fetch_t *fetch;
	lm_cadr_t *m = calloc(1, sizeof *m);
	lm_cadr_executed_t x = {
	    .word = UINT64_MAX, .prom = true, .written = true, .dest = 07777,
	    .out = 0xffffffffu};
	lm_micro_line_t l;

	LM_CHECK(lm_cadr_fetch_size() <= sizeof storage && lm_cadr_fetch_align() <= 16);
	fetch = lm_cadr_fetch_init(storage, sizeof storage);
	LM_CHECK(fetch != NULL && m != NULL);
	if (fetch == NULL || m == NULL) {
		free(m);
		return;
	}
	lm_cadr_init(m, fetch);
	lm_cadr_fetch_write_mode(fetch, UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS);
	m->counts.steps = 4;
	m->opc[0] = 044;
	m->upc = 045;
	m->pending.unpc = 046;
	m->pending.inhibit = true;
	m->page_fault = true;
	m->q = 1;
	m->vma = 2;
	m->md = 3;
	m->lc = 0123;
	m->need_fetch = true;
	m->interrupt_control = (UINT32_C(1) << 29) | (UINT32_C(1) << 27);
	m->pdl_pointer = 01777;
	m->pdl_index = 5;
	m->spc_pointer = 3;
	m->spc[3] = 0777777;

	l = lm_micro_sample(m, &x, true);
	LM_CHECK(l.field[LM_MICRO_STEP] == 3);
	LM_CHECK(l.field[LM_MICRO_UPC] == 044 && l.field[LM_MICRO_NEXT] == 045 &&
	         l.field[LM_MICRO_UNPC] == 046);
	/* prom, written, inhibit, fault, interrupt and promdisabled; not inhibited. */
	LM_CHECK(l.field[LM_MICRO_FLAGS] == 0175);
	LM_CHECK(l.field[LM_MICRO_WORD] == LM_CADR_WORD48_MASK);
	LM_CHECK(l.field[LM_MICRO_DEST] == 07777 && l.field[LM_MICRO_OUT] == 0xffffffffu);
	/* LC with interrupt-control bits 29 and 27 and need-fetch in bit 31. */
	LM_CHECK(l.field[LM_MICRO_LC] == 025000000123);
	LM_CHECK(l.field[LM_MICRO_IC] == 05000000000);
	LM_CHECK(l.field[LM_MICRO_PDLP] == 01777 && l.field[LM_MICRO_PDLI] == 5);
	LM_CHECK(l.field[LM_MICRO_SPCP] == 3 && l.field[LM_MICRO_SPC] == 0777777);

	/* An inhibited step executed no word (lm_step leaves 0) and wrote nothing. */
	x.inhibited = true;
	x.word = 0;
	x.written = false;
	l = lm_micro_sample(m, &x, false);
	LM_CHECK(l.field[LM_MICRO_FLAGS] == 0133);
	LM_CHECK(l.field[LM_MICRO_WORD] == 0);
	LM_CHECK(l.field[LM_MICRO_DEST] == 0 && l.field[LM_MICRO_OUT] == 0);
	free(m);
}

LM_TEST(micro_digest_equals_the_ruby_readers)
{
	lm_micro_entry_t e[4];
	char error[160];
	uint64_t digest = LM_MICRO_DIGEST_BASIS;
	int n = read_all(HEADER WINDOW_0 WINDOW_1 WINDOW_2 "E 3\n", e, 4, error, sizeof error);

	LM_CHECK(n == 4);
	for (int i = 0; i < 3 && n == 4; i++) {
		digest = lm_micro_digest_fold(digest, &e[i].s);
		LM_CHECK(digest == window_digest[i]);
	}
	/* tests/tools/test_micro_record.rb's independent FNV-1a of its LINE. */
	n = read_all(HEADER "S 7 12 13 14 25 1234567012345670 3021 17 20 21 22 23 24 25 26 27 30\n",
	             e, 1, error, sizeof error);
	LM_CHECK(n == 1 &&
	         lm_micro_digest_fold(LM_MICRO_DIGEST_BASIS, &e[0].s) == UINT64_C(0x77dc4e5b7535411a));
}

LM_TEST(micro_writer_writes_s_lines_of_the_window_and_its_end)
{
	lm_micro_entry_t e[3];
	char error[160];
	bool done;
	char *text;
	int n = read_all(HEADER WINDOW_0 WINDOW_1 WINDOW_2, e, 3, error, sizeof error);
	lm_micro_line_t lines[3];

	LM_CHECK(n == 3);
	for (int i = 0; i < 3; i++)
		lines[i] = e[i].s;
	text = write_window(lines, 3, 1, 2, 0, &done);
	LM_CHECK(done);
	LM_CHECK(text != NULL &&
	         strcmp(text, "# lm micro record 1\n# window: start 1, steps 2, digest every 0\n" WINDOW_1
	                      WINDOW_2 "E 3\n") == 0);
	free(text);
}

LM_TEST(micro_writer_digests_every_k_steps_and_the_windows_last)
{
	lm_micro_entry_t e[3];
	char error[160];
	char expected[256];
	bool done;
	char *text;
	lm_micro_line_t lines[3];

	LM_CHECK(read_all(HEADER WINDOW_0 WINDOW_1 WINDOW_2, e, 3, error, sizeof error) == 3);
	for (int i = 0; i < 3; i++)
		lines[i] = e[i].s;
	text = write_window(lines, 3, 0, 3, 2, &done);
	snprintf(expected, sizeof expected,
	         "# lm micro record 1\n# window: start 0, steps 3, digest every 2\n"
	         "D 1 %016llx\nD 2 %016llx\nE 3\n",
	         (unsigned long long)window_digest[1], (unsigned long long)window_digest[2]);
	LM_CHECK(done);
	LM_CHECK(text != NULL && strcmp(text, expected) == 0);
	free(text);
}

LM_TEST(micro_writer_ends_a_run_cut_short)
{
	lm_micro_line_t lines[5];
	bool done;
	char *text;

	for (int i = 0; i < 5; i++)
		lines[i] = line_at((uint64_t)i);
	/* A bounded window cut short: the last D line, no E. */
	text = write_window(lines, 5, 0, 100, 2, &done);
	LM_CHECK(!done);
	LM_CHECK(text != NULL && strstr(text, "\nD 1 ") && strstr(text, "\nD 3 ") &&
	         strstr(text, "\nD 4 ") && !strstr(text, "\nE "));
	free(text);
	/* An open window is complete when the run ends. */
	text = write_window(lines, 5, 3, 0, 0, &done);
	LM_CHECK(text != NULL && strstr(text, "\nS 3 3 0 0 0 0 0 0 11 ") && strstr(text, "\nE 5\n"));
	free(text);
	/* A run that never reached the window writes no line. */
	text = write_window(lines, 5, 10, 0, 0, &done);
	LM_CHECK(text != NULL && !strstr(text, "\nS ") && !strstr(text, "\nE "));
	free(text);
}

LM_TEST(micro_reader_refuses_malformed_records)
{
	char longline[400];

	memset(longline, '#', sizeof longline - 2u);
	longline[sizeof longline - 2u] = '\n';
	longline[sizeof longline - 1u] = '\0';

	LM_CHECK(!refused(HEADER WINDOW_0 WINDOW_1 "E 2\n"));
	LM_CHECK(refused(""));
	LM_CHECK(refused("# usim adapter trace 2\n" WINDOW_0));
	LM_CHECK(refused(HEADER "S 00 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 0 0 0 01 23 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 0 40000 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 2000000 0\n"));
	LM_CHECK(refused(HEADER "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 0 0 0 1 28 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 18446744073709551616 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER "S 0  0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n"));
	LM_CHECK(refused(HEADER WINDOW_0 WINDOW_0));
	LM_CHECK(refused(HEADER WINDOW_0 WINDOW_2));
	LM_CHECK(refused(HEADER WINDOW_0 "D 1 0123456789abcdef\n"));
	LM_CHECK(refused(HEADER "D 4 0123456789abcdef\nD 4 0123456789abcdef\n"));
	LM_CHECK(refused(HEADER "D 4 0123456789ABCDEF\n"));
	LM_CHECK(refused(HEADER "D 4 0123456789abcde\n"));
	LM_CHECK(refused(HEADER "E 0\n"));
	LM_CHECK(refused(HEADER WINDOW_0 "E 2\n"));
	LM_CHECK(refused(HEADER WINDOW_0 "E 1\n# after\n"));
	LM_CHECK(refused(HEADER WINDOW_0 "X 1\n"));
	LM_CHECK(refused(HEADER "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0"));
	LM_CHECK(refused(HEADER "# a tab\there\n"));
	LM_CHECK(refused(HEADER "# \x80\n"));
	{
		char text[sizeof HEADER + sizeof longline];

		snprintf(text, sizeof text, "%s%s", HEADER, longline);
		LM_CHECK(refused(text));
	}
}

/* Compares two texts as records. */
static lm_micro_outcome_t
compare(const char *ref, const char *t0, uint64_t start, lm_micro_diff_t *d)
{
	FILE *a = text_stream(ref), *b = text_stream(t0);
	lm_micro_outcome_t outcome = LM_MICRO_REFUSED;

	if (a != NULL && b != NULL)
		outcome = lm_micro_compare(a, b, start, d);
	if (a != NULL)
		fclose(a);
	if (b != NULL)
		fclose(b);
	return outcome;
}

static char *
report(const lm_micro_diff_t *d)
{
	char *text = NULL;
	size_t size = 0;
	FILE *f = open_memstream(&text, &size);

	if (f == NULL)
		return NULL;
	lm_micro_report(f, d);
	fclose(f);
	return text;
}

LM_TEST(micro_compare_finds_the_same_records_same)
{
	lm_micro_diff_t d;

	/* Headers and comments differ by producer and are not compared. */
	LM_CHECK(compare(HEADER WINDOW_0 WINDOW_1 "E 2\n",
	                 "# lm micro record 1\n# window\n" WINDOW_0 WINDOW_1 "E 2\n", 0,
	                 &d) == LM_MICRO_SAME);
}

LM_TEST(micro_compare_names_the_first_differing_step_and_field)
{
	lm_micro_diff_t d;
	char *text;
	const char *t0 = HEADER WINDOW_0 WINDOW_1
	    "S 2 1 45 46 25 7777777777777777 7777 37777777777 7 2 3 25000000123 1777 5 37 777777 "
	    "5000000000\n";

	LM_CHECK(compare(HEADER WINDOW_0 WINDOW_1 WINDOW_2 "E 3\n", t0, 0, &d) == LM_MICRO_DIFFER);
	LM_CHECK(d.fields == UINT32_C(1) << LM_MICRO_Q);
	LM_CHECK(d.ref.s.field[LM_MICRO_STEP] == 2 && d.ref.line_number == 4 &&
	         d.t0.s.field[LM_MICRO_Q] == 7);
	text = report(&d);
	LM_CHECK(text != NULL && strstr(text, "first divergence at step 2, upc 1\n") &&
	         strstr(text, "\n  q ") && strstr(text, "word executed (reference): 7777777777777777") &&
	         strstr(text, " opcode 3 "));
	free(text);
}

LM_TEST(micro_compare_reports_an_incomplete_record)
{
	lm_micro_diff_t d;
	char *text;

	LM_CHECK(compare(HEADER WINDOW_0 WINDOW_1 "E 2\n", HEADER WINDOW_0 WINDOW_1, 0, &d) ==
	         LM_MICRO_INCOMPLETE);
	LM_CHECK(d.side == LM_MICRO_T0 && d.any && d.last == 1);
	text = report(&d);
	LM_CHECK(text != NULL && strstr(text, "the T0 record is incomplete") &&
	         strstr(text, "agree to step 1"));
	free(text);
	/* Two incomplete records are not the same either. */
	LM_CHECK(compare(HEADER WINDOW_0, HEADER WINDOW_0, 0, &d) == LM_MICRO_INCOMPLETE);
	LM_CHECK(d.side == LM_MICRO_BOTH);
}

LM_TEST(micro_compare_names_the_first_differing_digest_window)
{
	lm_micro_diff_t d;
	char *text;

	LM_CHECK(compare(HEADER "D 9 00000000000000aa\nD 19 00000000000000bb\nE 20\n",
	                 HEADER "D 9 00000000000000aa\nD 19 00000000000000cc\nE 20\n", 0,
	                 &d) == LM_MICRO_DIFFER);
	LM_CHECK(d.first_step == 10);
	text = report(&d);
	LM_CHECK(text != NULL && strstr(text, "first divergence in steps 10 to 19\n") &&
	         strstr(text, "micro_start = 10, micro_steps = 10, micro_digest = 0") &&
	         strstr(text, "lm micro-record --start 10 --steps 10 --digest 0"));
	free(text);
	/* The first window starts at the window's start. */
	LM_CHECK(compare(HEADER "D 109 00000000000000aa\nE 110\n",
	                 HEADER "D 109 00000000000000ab\nE 110\n", 100, &d) == LM_MICRO_DIFFER);
	LM_CHECK(d.first_step == 100);
}

LM_TEST(micro_compare_tells_a_run_cut_short_from_another_interval)
{
	lm_micro_diff_t d;
	char *text;

	/* T0's run ended at step 14, inside the window of steps 10 to 19. */
	LM_CHECK(compare(HEADER "D 9 00000000000000aa\nD 19 00000000000000bb\nE 20\n",
	                 HEADER "D 9 00000000000000aa\nD 14 00000000000000cc\n", 0,
	                 &d) == LM_MICRO_DIFFER);
	text = report(&d);
	LM_CHECK(text != NULL && strstr(text, "the T0 record's run ended inside the window of steps 10 to 19") &&
	         strstr(text, "--start 10 --steps 5 --digest 0"));
	free(text);
	/* A complete record of another length is another window. */
	LM_CHECK(compare(HEADER "D 9 00000000000000aa\nD 19 00000000000000bb\nE 20\n",
	                 HEADER "D 9 00000000000000aa\nD 14 00000000000000cc\nE 15\n", 0,
	                 &d) == LM_MICRO_REFUSED);
	/* A record that goes on after the smaller step has another interval. */
	LM_CHECK(compare(HEADER "D 9 00000000000000aa\nD 19 00000000000000bb\nE 20\n",
	                 HEADER "D 4 00000000000000aa\nD 9 00000000000000aa\nE 10\n", 0,
	                 &d) == LM_MICRO_REFUSED);
}

LM_TEST(micro_compare_decodes_t0s_word_where_the_reference_executed_none)
{
	lm_micro_diff_t d;
	char *text;

	LM_CHECK(compare(HEADER WINDOW_0 "E 1\n", HEADER "S 0 0 0 1 21 0 0 0 0 0 0 0 0 0 0 0 0\nE 1\n",
	                 0, &d) == LM_MICRO_DIFFER);
	text = report(&d);
	LM_CHECK(text != NULL && strstr(text, "word executed (T0): 0") &&
	         !strstr(text, "word executed (reference)"));
	free(text);
}

LM_TEST(micro_compare_refuses_records_of_other_windows)
{
	lm_micro_diff_t d;

	/* The window must begin at start. */
	LM_CHECK(compare(HEADER WINDOW_1 "E 2\n", HEADER WINDOW_1 "E 2\n", 0, &d) == LM_MICRO_REFUSED);
	LM_CHECK(compare(HEADER "D 9 00000000000000aa\nE 10\n", HEADER "D 9 00000000000000aa\nE 10\n",
	                 100, &d) == LM_MICRO_REFUSED);

	LM_CHECK(compare(HEADER WINDOW_0, HEADER "D 0 00000000000000aa\n", 0, &d) == LM_MICRO_REFUSED);
	LM_CHECK(compare(HEADER WINDOW_0, HEADER WINDOW_1, 0, &d) == LM_MICRO_REFUSED);
	LM_CHECK(compare(HEADER WINDOW_0, HEADER "S 0 0 0 01 23 0 0 0 0 0 0 0 0 0 0 0 0\n", 0, &d) ==
	         LM_MICRO_REFUSED);
	LM_CHECK(strstr(d.error, "T0 record: line 2: ") != NULL);
}
