/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The lockstep pieces of tools/lm (docs/lockstep.md 3, 5.3, 9): the
 * digest against a byte-wise FNV-1a written here, the trace line parser
 * and stream reader, the event log reader, and the record and checkpoint
 * comparison on a committed fixture's entry image, read from the
 * repository root.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../tools/lm/checkpoint.h"
#include "../../tools/lm/events.h"
#include "../../tools/lm/lockstep.h"
#include "../../tools/lm/state_records.h"
#include "lm/address_layout.h"
#include "lm/load.h"
#include "lm/pht.h"
#include "lm_test.h"

/* FNV-1a 64 over `n` bytes, the textbook loop. */
static uint64_t
fnv_bytes(uint64_t h, const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		h = (h ^ p[i]) * UINT64_C(0x100000001b3);
	return h;
}

static void
le32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

LM_TEST(lockstep_digest_is_fnv1a_over_pc_sp_tos_fp_little_endian)
{
	const lm_record_t r[2] = {
		{.count = 1, .pc = 01234567, .inst = 0177777, .sp = 0634215,
		    .tos = 030600000005u, .fp = 0634205, .upc = 7},
		{.count = 2, .pc = 01234571, .sp = 0634216, .tos = 0xdeadbeefu,
		    .fp = 0634205},
	};
	uint8_t bytes[32];
	uint64_t h = LM_DIGEST_BASIS;

	for (unsigned i = 0; i < 2; i++) {
		le32(bytes + 16 * i + 0, r[i].pc);
		le32(bytes + 16 * i + 4, r[i].sp);
		le32(bytes + 16 * i + 8, r[i].tos);
		le32(bytes + 16 * i + 12, r[i].fp);
		h = lm_digest_fold(h, &r[i]);
	}
	LM_CHECK(LM_DIGEST_BASIS == UINT64_C(0xcbf29ce484222325));
	LM_CHECK(h == fnv_bytes(UINT64_C(0xcbf29ce484222325), bytes, 32));
	bytes[9] ^= 1;
	LM_CHECK(h != fnv_bytes(UINT64_C(0xcbf29ce484222325), bytes, 32));
}

LM_TEST(lockstep_trace_lines_parse_within_their_widths)
{
	lm_trace_line_t l;

	LM_CHECK(lm_trace_parse("I 52816 166 51524744 42401 634215 "
	    "600000000 634205", &l) == NULL && l.kind == LM_TRACE_I &&
	    l.count == 52816 && l.record.pc == 051524744 &&
	    l.record.inst == 042401 && l.record.tos == 0600000000);
	LM_CHECK(lm_trace_parse("D 0 0123456789abcdef", &l) == NULL &&
	    l.kind == LM_TRACE_D && l.digest == UINT64_C(0x0123456789abcdef));
	LM_CHECK(lm_trace_parse("X 7 tick", &l) == NULL && l.kind == LM_TRACE_X &&
	    strcmp(l.event, "tick") == 0);
	LM_CHECK(lm_trace_parse("# anything", &l) == NULL &&
	    l.kind == LM_TRACE_COMMENT);
	/* pc 26 bits, inst 16, sp and fp 24, tos 32. */
	LM_CHECK(lm_trace_parse("I 1 0 400000000 0 0 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 200000 0 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 100000000 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 40000000000 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 37777777777 77777777", &l) == NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 0 100000000", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 0 0 0 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I 1 0 0 8 0 0 0", &l) != NULL);
	/* Counts: decimal, no sign, no leading zero, 64 bits. */
	LM_CHECK(lm_trace_parse("I 01 0 0 0 0 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("I +1 0 0 0 0 0 0", &l) != NULL);
	LM_CHECK(lm_trace_parse("D 18446744073709551615 0000000000000000",
	    &l) == NULL);
	LM_CHECK(lm_trace_parse("D 18446744073709551616 0000000000000000",
	    &l) != NULL);
	/* Digests: exactly 16 lower-case hex digits. */
	LM_CHECK(lm_trace_parse("D 1 0123456789ABCDEF", &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0123456789abcdef0", &l) != NULL);
	LM_CHECK(lm_trace_parse("D 1 0123456789abcde", &l) != NULL);
	LM_CHECK(lm_trace_parse("X 1 keyboard", &l) != NULL);
	LM_CHECK(lm_trace_parse("Q 1", &l) != NULL);
	LM_CHECK(lm_trace_parse("", &l) != NULL);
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

