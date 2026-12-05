/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The lockstep pieces of tools/lm (docs/lockstep.md 2 and 3): the
 * trace line parser and stream reader, and the event log reader. The
 * record digest is the core's (tests/unit/test_cadr_boundary.c).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/events.h"
#include "../../tools/lm/lockstep.h"
#include "lm_test.h"

LM_TEST(lockstep_trace_lines_parse_within_their_widths)
{
	lm_trace_line_t l;

	LM_CHECK(lm_trace_parse("I 52816 166 51524744 42401 634215 "
	    "600000000 634205", 2, &l) == NULL && l.kind == LM_TRACE_I &&
	    l.count == 52816 && l.record.pc == 051524744 &&
	    l.record.inst == 042401 && l.record.tos == 0600000000);
	LM_CHECK(lm_trace_parse("D 0 0123456789abcdef", 2, &l) == NULL &&
	    l.kind == LM_TRACE_D && l.digest == UINT64_C(0x0123456789abcdef));
	LM_CHECK(lm_trace_parse("X 7 tick", 2, &l) == NULL && l.kind == LM_TRACE_X &&
	    strcmp(l.event, "tick") == 0);
	LM_CHECK(lm_trace_parse("# anything", 2, &l) == NULL &&
	    l.kind == LM_TRACE_COMMENT);
	/* pc 26 bits, inst 16, sp and fp 24, tos 32. */
	LM_CHECK(lm_trace_parse("I 1 0 400000000 0 0 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 200000 0 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 100000000 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 40000000000 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 37777777777 77777777", 2, &l) == NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 0 100000000", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 0 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 8 0 0 0", 2, &l) != NULL);
	/* Counts: decimal, no sign, no leading zero, 64 bits. */
	LM_CHECK(lm_trace_parse("I 01 0 0 0 0 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("I +1 0 0 0 0 0 0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("D 18446744073709551615 0000000000000000", 2, &l) == NULL);
	LM_CHECK(lm_trace_parse("D 18446744073709551616 0000000000000000", 2, &l) != NULL);
	/* Digests: exactly 16 lower-case hex digits. */
	LM_CHECK(lm_trace_parse("D 1 0123456789ABCDEF", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0123456789abcdef0", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0123456789abcde", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("X 1 keyboard", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("Q 1", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("", 2, &l) != NULL);
}

/* Reads `text` as a trace to its end; the rule of a refusal, or NULL. */
static const char *
read_trace(const char *text, uint64_t *lines, uint64_t *lineno)
{
	FILE *f = fmemopen((void *)(uintptr_t)text, strlen(text), "r");
	lm_trace_reader_t r = {.f = f, .path = "t"};
	lm_trace_line_t l;
	const char *rule = NULL;
	lm_trace_read_t got;

	*lines = 0;
	if (f == NULL)
		return "fmemopen failed";
	while ((got = lm_trace_next(&r, &l, &rule)) == LM_TRACE_LINE)
		++*lines;
	fclose(f);
	*lineno = r.lineno;
	return got == LM_TRACE_END ? NULL : rule;
}

LM_TEST(lockstep_trace_reader_checks_header_length_and_order)
{
	char long_line[200];
	char text[300];
	uint64_t n, at;

	LM_CHECK(read_trace("# usim adapter trace 2\n# x\nD 1 0000000000000000\n"
	    "I 1 0 0 0 0 0 0\nX 1 tick\nI 2 0 0 0 0 0 0\n", &n, &at) == NULL &&
	    n == 4);
	LM_CHECK(read_trace("# lm trace 2\nI 1 0 0 0 0 0 0\n", &n, &at) == NULL);
	LM_CHECK(read_trace("# usim adapter trace 1\n", &n, &at) != NULL &&
	    at == 1);
	LM_CHECK(read_trace("", &n, &at) != NULL);
	LM_CHECK(read_trace("# lm trace 2\nI 2 0 0 0 0 0 0\nD 1 "
	    "0000000000000000\n", &n, &at) != NULL && at == 3);
	LM_CHECK(read_trace("# lm trace 2\nI 2 0 0 0 0 0 0\nI 2 0 0 0 0 0 0\n",
	    &n, &at) != NULL);
	LM_CHECK(read_trace("# lm trace 2\nI 2 0 0 0 0 0 0", &n, &at) != NULL);
	LM_CHECK(read_trace("# lm trace 2\nI 2 0 0 0 0 0\t0\n", &n, &at) !=
	    NULL);
	/* 128 bytes pass, 129 do not. */
	memset(long_line, 'x', sizeof long_line);
	long_line[0] = '#';
	long_line[128] = '\0';
	snprintf(text, sizeof text, "# lm trace 2\n%s\n", long_line);
	LM_CHECK(read_trace(text, &n, &at) == NULL);
	long_line[128] = 'x';
	long_line[129] = '\0';
	snprintf(text, sizeof text, "# lm trace 2\n%s\n", long_line);
	LM_CHECK(read_trace(text, &n, &at) != NULL && at == 2);
}

static const char *
parse_log(const char *text, lm_event_log_t *log)
{
	uint64_t lineno;

	return lm_event_log_parse((const uint8_t *)text, strlen(text), log,
	    &lineno);
}

LM_TEST(lockstep_event_log_is_checked_whole_and_yields_each_event)
{
	static lm_event_log_t log;
	lm_event_t ev;

	LM_CHECK(parse_log(LM_EVENTS_HEADER "\n# c\n150 type 12/2/86 12:00\n"
	    "150 key return\n# c\n160 key 7\n170 key 177\n180 chaos 1 177777\n",
	    &log) == NULL);
	LM_CHECK(log.events == 5);
	LM_CHECK(log.source.next(log.source.ctx, 0, &ev) && ev.count == 150 &&
	    ev.kind == LM_EVENT_OTHER && strstr(ev.what, "type") != NULL);
	/* A key name, even a digit, has no code without a key table. */
	LM_CHECK(log.source.next(log.source.ctx, 1, &ev) && ev.count == 150 &&
	    ev.kind == LM_EVENT_OTHER && strstr(ev.what, "names a key") != NULL);
	LM_CHECK(log.source.next(log.source.ctx, 2, &ev) && ev.count == 160 &&
	    ev.kind == LM_EVENT_OTHER);
	LM_CHECK(log.source.next(log.source.ctx, 3, &ev) && ev.count == 170 &&
	    ev.kind == LM_EVENT_KEY && ev.code == 0177);
	LM_CHECK(log.source.next(log.source.ctx, 4, &ev) && ev.count == 180 &&
	    ev.kind == LM_EVENT_CHAOS && ev.nwords == 2 && ev.words[0] == 1 &&
	    ev.words[1] == 0177777);
	LM_CHECK(!log.source.next(log.source.ctx, 5, &ev));
	/* Asking again, or for an earlier event, walks back. */
	LM_CHECK(log.source.next(log.source.ctx, 3, &ev) && ev.code == 0177);
	LM_CHECK(log.source.next(log.source.ctx, 0, &ev) && ev.count == 150);
	LM_CHECK(parse_log("", &log) == NULL && log.events == 0 &&
	    !log.source.next(log.source.ctx, 0, &ev));
	LM_CHECK(parse_log("# usim adapter events 1: other\n", &log) != NULL);
	LM_CHECK(parse_log("5 key 100000000\n", &log) != NULL);
	LM_CHECK(parse_log("5 key 77777777\n", &log) == NULL);
	LM_CHECK(parse_log("5 chaos 200000\n", &log) != NULL);
	LM_CHECK(parse_log("5 chaos 1 \n", &log) != NULL);
	LM_CHECK(parse_log("5 chaos\n", &log) != NULL);
	LM_CHECK(parse_log("5 chaos \n", &log) != NULL);
	LM_CHECK(parse_log("5 key a b\n", &log) != NULL);
	LM_CHECK(parse_log("5 mouse 1\n", &log) != NULL);
	LM_CHECK(parse_log("6 key a\n5 key a\n", &log) != NULL);
	LM_CHECK(parse_log("-1 key a\n", &log) != NULL);
}

/* "7 chaos" and n words "177777" (decimal n), with a newline. */
static const char *
chaos_line(char *buf, size_t n)
{
	char *at = buf;

	memcpy(at, "7 chaos", 7);
	at += 7;
	for (size_t i = 0; i < n; i++, at += 7)
		memcpy(at, " 177777", 7);
	memcpy(at, "\n", 2);
	return buf;
}

LM_TEST(lockstep_event_log_chaos_lines_hold_1_to_255_words)
{
	static lm_event_log_t log;
	static char buf[8 + 7 * 256 + 2];
	lm_event_t ev;

	LM_CHECK(parse_log(chaos_line(buf, 255), &log) == NULL);
	LM_CHECK(log.source.next(log.source.ctx, 0, &ev) &&
	    ev.kind == LM_EVENT_CHAOS && ev.count == 7 && ev.nwords == 255 &&
	    ev.words[254] == 0177777);
	/* Asked again, the kept event answers with the same words. */
	LM_CHECK(log.source.next(log.source.ctx, 0, &ev) && ev.nwords == 255 &&
	    ev.words[0] == 0177777);
	LM_CHECK(parse_log(chaos_line(buf, 256), &log) != NULL);
	LM_CHECK(parse_log("7 chaos 2400 4\n8 key 15\n", &log) == NULL);
	LM_CHECK(log.source.next(log.source.ctx, 1, &ev) &&
	    ev.kind == LM_EVENT_KEY && ev.code == 015);
	LM_CHECK(log.source.next(log.source.ctx, 0, &ev) &&
	    ev.kind == LM_EVENT_CHAOS && ev.nwords == 2 && ev.words[0] == 02400 &&
	    ev.words[1] == 4);
}

/* The line lm_event_log_parse refuses text at, or 0 when it accepts it. */
static uint64_t
refused_line(const char *text)
{
	static lm_event_log_t log;
	uint64_t lineno;

	return lm_event_log_parse((const uint8_t *)text, strlen(text), &log,
	    &lineno) != NULL ? lineno : 0;
}

LM_TEST(lockstep_event_log_mouse_lines_take_7_3s_form_and_ranges)
{
	static lm_event_log_t log;
	lm_event_t ev;
	static const char *const refused[] = {
	    "+5 0 0", "05 0 0", "-0 0 0", "2048 0 0", "-2049 0 0", "0 2048 0",
	    "0 -05 0", "0 0 8", "0 0 07", "0 0 10", "0 0 -1", "0  0 0", "0 0 0 ",
	    "0 0", "0 0 0 0", "0\t0 0", "- 0 0", "0 0 x", "1x 0 0", "0 0 ",
	    "99999999999999999999999 0 0"};

	LM_CHECK(parse_log("5 mouse -2048 2047 7\n6 mouse 0 0 0\n"
	    "7 mouse 12 -1 4\n", &log) == NULL && log.events == 3);
	LM_CHECK(log.source.next(log.source.ctx, 0, &ev) && ev.count == 5 &&
	    ev.kind == LM_EVENT_MOUSE && ev.dx == -2048 && ev.dy == 2047 &&
	    ev.switches == 7);
	LM_CHECK(log.source.next(log.source.ctx, 1, &ev) &&
	    ev.kind == LM_EVENT_MOUSE && ev.dx == 0 && ev.dy == 0 &&
	    ev.switches == 0);
	LM_CHECK(log.source.next(log.source.ctx, 2, &ev) && ev.count == 7 &&
	    ev.dx == 12 && ev.dy == -1 && ev.switches == 4);

	/* Each other spelling is refused, at its line. */
	for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
		char text[128];

		snprintf(text, sizeof text, "1 key 15\n2 mouse %s\n", refused[i]);
		LM_CHECK(refused_line(text) == 2);
	}
	LM_CHECK(refused_line("1 mouse\n") == 1);
	LM_CHECK(refused_line("1 mouse \n") == 1);
	LM_CHECK(refused_line("1 mouse 0 0\n") == 1);
}

/*
 * The rule lm_event_log_run_events breaks on text, with the event's number
 * in *index. The chaos words the events point into are kept until the
 * next call.
 */
static const char *
run_events(const char *text, lm_cadr_event_t **events, size_t *count,
    uint64_t *index)
{
	static lm_event_log_t log;
	static uint32_t *words;
	const char *rule;

	free(words);
	words = NULL;
	*events = NULL;
	*count = 0;
	if (parse_log(text, &log) != NULL)
		return "the log is refused";
	if (log.events > 0 &&
	    (*events = calloc((size_t)log.events, sizeof **events)) == NULL)
		return "out of memory";
	if (log.chaos_words > 0 &&
	    (words = calloc((size_t)log.chaos_words, sizeof *words)) == NULL) {
		free(*events);
		*events = NULL;
		return "out of memory";
	}
	if ((rule = lm_event_log_run_events(&log, *events, words, index)) !=
	    NULL) {
		free(*events);
		*events = NULL;
		return rule;
	}
	*count = (size_t)log.events;
	return NULL;
}

LM_TEST(lockstep_event_log_run_events_are_the_run_loops_words_in_order)
{
	lm_cadr_event_t *events;
	size_t count;
	uint64_t index;

	LM_CHECK(run_events(LM_EVENTS_HEADER "\n150000000 key 76200121\n"
	    "# c\n150000000 key 76200521\n150000002 key 77777777\n",
	    &events, &count, &index) == NULL);
	LM_CHECK(count == 3 && events != NULL);
	LM_CHECK(events[0].count == 150000000 && events[0].word == 076200121 &&
	    events[0].kind == LM_CADR_EVENT_KEY);
	LM_CHECK(events[1].count == 150000000 && events[1].word == 076200521);
	LM_CHECK(events[2].count == 150000002 && events[2].word == 077777777);
	free(events);
	LM_CHECK(run_events("# nothing\n", &events, &count, &index) == NULL &&
	    count == 0 && events == NULL);
}

LM_TEST(lockstep_event_log_run_events_carry_mouse_events_in_log_order)
{
	lm_cadr_event_t *events;
	size_t count;
	uint64_t index;

	LM_CHECK(run_events("10 key 15\n10 mouse -2048 2047 5\n11 key 16\n",
	    &events, &count, &index) == NULL);
	LM_CHECK(count == 3 && events != NULL);
	LM_CHECK(events[0].kind == LM_CADR_EVENT_KEY && events[0].word == 015);
	LM_CHECK(events[1].kind == LM_CADR_EVENT_MOUSE && events[1].count == 10 &&
	    events[1].dx == -2048 && events[1].dy == 2047 &&
	    events[1].switches == 5);
	LM_CHECK(events[2].kind == LM_CADR_EVENT_KEY && events[2].count == 11 &&
	    events[2].word == 016);
	free(events);
}

LM_TEST(lockstep_event_log_chaos_events_are_packets_in_log_order)
{
	static lm_event_log_t log;
	lm_cadr_event_t *events;
	size_t count;
	uint64_t index;

	/* The parse counts the words the run loop's packets need. */
	LM_CHECK(parse_log("1 chaos 1 177777\n2 key 15\n3 chaos 0\n", &log) ==
	    NULL && log.chaos_words == 3);
	LM_CHECK(parse_log("1 key 15\n", &log) == NULL && log.chaos_words == 0);

	LM_CHECK(run_events("1 chaos 1 177777\n1 key 15\n2 mouse 1 2 0\n"
	    "3 chaos 0\n", &events, &count, &index) == NULL);
	LM_CHECK(count == 4 && events != NULL);
	LM_CHECK(events[0].kind == LM_CADR_EVENT_CHAOS && events[0].count == 1 &&
	    events[0].nwords == 2 && events[0].words[0] == 1 &&
	    events[0].words[1] == 0177777);
	LM_CHECK(events[1].kind == LM_CADR_EVENT_KEY && events[1].word == 015);
	LM_CHECK(events[2].kind == LM_CADR_EVENT_MOUSE);
	LM_CHECK(events[3].kind == LM_CADR_EVENT_CHAOS && events[3].count == 3 &&
	    events[3].nwords == 1 && events[3].words[0] == 0);
	/* Each packet has words of its own, after the one before it. */
	LM_CHECK(events[3].words == events[0].words + 2);
	free(events);
}

/* A source whose one event is a packet of `forged_nwords` words. */
static uint32_t forged_nwords;

static bool
forged_packet(void *ctx, uint64_t index, lm_event_t *ev)
{
	static const uint16_t words[LM_EVENT_CHAOS_MAX_WORDS + 1];

	(void)ctx;
	*ev = (lm_event_t){.count = index, .kind = LM_EVENT_CHAOS, .words = words,
	    .nwords = forged_nwords};
	return true;
}

LM_TEST(lockstep_event_log_run_events_refuse_a_packet_the_parse_did_not_count)
{
	static lm_event_log_t log;
	lm_cadr_event_t events[1];
	uint32_t words[LM_EVENT_CHAOS_MAX_WORDS + 1];
	uint64_t index;
	const char *rule;

	LM_CHECK(parse_log("1 chaos 1 2\n", &log) == NULL && log.chaos_words == 2);
	log.source.next = forged_packet;
	forged_nwords = 3;
	rule = lm_event_log_run_events(&log, events, words, &index);
	LM_CHECK(rule != NULL && strstr(rule, "more words") != NULL && index == 0);
	forged_nwords = 0;
	rule = lm_event_log_run_events(&log, events, words, &index);
	LM_CHECK(rule != NULL && strstr(rule, "1 to 255") != NULL);
	log.chaos_words = LM_EVENT_CHAOS_MAX_WORDS + 1;
	forged_nwords = LM_EVENT_CHAOS_MAX_WORDS + 1;
	rule = lm_event_log_run_events(&log, events, words, &index);
	LM_CHECK(rule != NULL && strstr(rule, "1 to 255") != NULL);
	forged_nwords = 2;
	LM_CHECK(lm_event_log_run_events(&log, events, words, &index) == NULL &&
	    events[0].nwords == 2 && events[0].words == words);
}

LM_TEST(lockstep_event_log_run_events_refuse_what_the_run_loop_cannot_deliver)
{
	/* Not NULL and not 0, so a refusal is seen to clear them. */
	lm_cadr_event_t *events = (lm_cadr_event_t *)&events;
	size_t count = 1;
	uint64_t index;
	const char *rule;

	/* Only a recording turns names and text into codes. */
	rule = run_events("1 key 15\n2 key return\n", &events, &count, &index);
	LM_CHECK(rule != NULL && strstr(rule, "key name") != NULL &&
	    index == 1 && events == NULL && count == 0);
	rule = run_events("1 type 12/2/86\n", &events, &count, &index);
	LM_CHECK(rule != NULL && strstr(rule, "type") != NULL && index == 0);
	/* The boot words (device contract 7.2), and a word just past them. */
	rule = run_events("1 key 77600046\n", &events, &count, &index);
	LM_CHECK(rule != NULL && strstr(rule, "boot word") != NULL);
	rule = run_events("1 key 15\n2 key 77600062\n", &events, &count, &index);
	LM_CHECK(rule != NULL && strstr(rule, "boot word") != NULL &&
	    index == 1);
	LM_CHECK(run_events("1 key 77600047\n", &events, &count, &index) ==
	    NULL && count == 1);
	free(events);
}


LM_TEST(lockstep_trace_version_3_lines_end_in_the_step)
{
	lm_trace_line_t l;

	LM_CHECK(lm_trace_parse("I 1 166 11537654 10 634010 34002327735 634010 2035603", 3, &l) == NULL &&
	         l.kind == LM_TRACE_I && l.count == 1 && l.record.fp == 0634010 && l.step == 2035603);
	LM_CHECK(lm_trace_parse("D 100000 0c53e7496c20f9b1 6415280", 3, &l) == NULL &&
	         l.digest == UINT64_C(0x0c53e7496c20f9b1) && l.step == 6415280);
	LM_CHECK(lm_trace_parse("X 0 device", 3, &l) == NULL && l.kind == LM_TRACE_X);

	/* Version 3 needs the step; version 2 refuses it. */
	LM_CHECK(lm_trace_parse("I 1 166 11537654 10 634010 34002327735 634010", 3, &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0c53e7496c20f9b1", 3, &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0c53e7496c20f9b1 01", 3, &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 166 11537654 10 634010 34002327735 634010 5", 2, &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0c53e7496c20f9b1 5", 2, &l) != NULL);
}

static const char trace_v3[] =
    "# usim adapter trace 3\n"
    "# a comment\n"
    "X 0 device\n"
    "I 1 166 11537654 10 634010 34002327735 634010 2035603\n"
    "I 2 166 11537656 142400 634014 4002330000 634010 2036388\n"
    "X 2 tick\n"
    "D 2 0123456789abcdef 2036388\n";

/* Compares trace_v3 with t0, filling *d; the verdict. */
static lm_trace_verdict_t
compare_with(const char *t0_text, lm_trace_diff_t *d)
{
	FILE *a = fmemopen((void *)(uintptr_t)trace_v3, strlen(trace_v3), "r");
	FILE *b = fmemopen((void *)(uintptr_t)t0_text, strlen(t0_text), "r");
	lm_trace_reader_t ref = {.f = a, .path = "ref"}, t0 = {.f = b, .path = "t0"};
	lm_trace_verdict_t v;

	LM_CHECK(a != NULL && b != NULL);
	v = lm_trace_compare(&ref, &t0, d);
	fclose(a);
	fclose(b);
	return v;
}

LM_TEST(lockstep_trace_compare_finds_one_swapped_field)
{
	lm_trace_diff_t d;

	/* The same records, an lm header and no X lines: the same. */
	LM_CHECK(compare_with("# lm trace 3\n"
	                      "I 1 166 11537654 10 634010 34002327735 634010 2035603\n"
	                      "I 2 166 11537656 142400 634014 4002330000 634010 2036388\n"
	                      "D 2 0123456789abcdef 2036388\n",
	                      &d) == LM_TRACE_SAME &&
	         d.compared == 3);

	/* sp and fp of record 2 swapped. */
	LM_CHECK(compare_with("# lm trace 3\n"
	                      "I 1 166 11537654 10 634010 34002327735 634010 2035603\n"
	                      "I 2 166 11537656 142400 634010 4002330000 634014 2036388\n"
	                      "D 2 0123456789abcdef 2036388\n",
	                      &d) == LM_TRACE_DIFFER &&
	         strcmp(d.field, "sp") == 0 && d.compared == 1 && d.ref.count == 2);

	/* Only the step differs. */
	LM_CHECK(compare_with("# lm trace 3\n"
	                      "I 1 166 11537654 10 634010 34002327735 634010 2035604\n",
	                      &d) == LM_TRACE_DIFFER &&
	         strcmp(d.field, "step") == 0);

	/* T0 ends first. */
	LM_CHECK(compare_with("# lm trace 3\n"
	                      "I 1 166 11537654 10 634010 34002327735 634010 2035603\n",
	                      &d) == LM_TRACE_SHORT &&
	         strcmp(d.ended, "t0") == 0 && d.compared == 1);

	/* A version 2 trace is refused against version 3. */
	LM_CHECK(compare_with("# lm trace 2\nI 1 166 11537654 10 634010 34002327735 634010\n", &d) ==
	             LM_TRACE_BAD &&
	         strcmp(d.path, "t0") == 0);
}
