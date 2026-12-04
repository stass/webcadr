/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The event log reader (events.h). The log is untrusted: its size and
 * line length are bounded, every byte is printable ASCII, and every line
 * is one of the four event forms with fields within their widths.
 * Provisional (docs/lockstep.md 9): key names and the words of one packet
 * are the event package's (plan S3.4); here any key name is accepted in
 * form, and only a key given by its code can be delivered. A chaos line
 * holds 1 to 255 (decimal) words of 16 bits (docs/device-contract.md
 * 13.6).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "events.h"

typedef struct cursor {
	const char *p;
	const char *end;
} cursor_t;

static bool
decimal(cursor_t *c, uint64_t *out)
{
	uint64_t v = 0;
	const char *s = c->p;

	if (s == c->end || *s < '0' || *s > '9' ||
	    (s[0] == '0' && s + 1 < c->end && s[1] >= '0' && s[1] <= '9'))
		return false;
	for (; s < c->end && *s >= '0' && *s <= '9'; s++) {
		unsigned d = (unsigned)(*s - '0');

		if (v > (UINT64_MAX - d) / 10u)
			return false;
		v = v * 10u + d;
	}
	c->p = s;
	*out = v;
	return true;
}

/*
 * An octal token within `bits` bits (at most 32), ending at a space or the
 * line's end, into *out.
 */
static bool
octal(cursor_t *c, unsigned bits, uint32_t *out)
{
	uint64_t v = 0;
	const char *s = c->p;

	if (s == c->end || *s == ' ')
		return false;
	for (; s < c->end && *s != ' '; s++) {
		if (*s < '0' || *s > '7')
			return false;
		v = v * 8u + (unsigned)(*s - '0');
		if (v >= (UINT64_C(1) << bits))
			return false;
	}
	c->p = s;
	*out = (uint32_t)v;
	return true;
}

static bool
word(cursor_t *c, const char *w)
{
	size_t n = strlen(w);

	if ((size_t)(c->end - c->p) <= n || memcmp(c->p, w, n) != 0 ||
	    c->p[n] != ' ')
		return false;
	c->p += n + 1;
	return true;
}

/* `key CODE` or `key NAME`: one token, no space. */
static const char *
key(cursor_t *c, lm_event_t *ev)
{
	const char *s = c->p;
	bool all_octal = true;

	if (s == c->end)
		return "a key line names no key";
	for (; s < c->end; s++) {
		if (*s == ' ')
			return "a key line has more than one field";
		all_octal = all_octal && *s >= '0' && *s <= '7';
	}
	/* 0 to 9 are key names; a longer octal token is a code. */
	if (!all_octal || c->end - c->p == 1) {
		ev->what = "a replayed key event names a key, and no key table "
		    "translates names to codes (S3.4)";
		return NULL;
	}
	if (!octal(c, 24, &ev->code))
		return "a key code is not within 24 bits";
	ev->kind = LM_EVENT_KEY;
	return NULL;
}

/* `chaos W...`: its words into words[], which *ev points to. */
static const char *
chaos(cursor_t *c, lm_event_t *ev, uint16_t words[LM_EVENT_CHAOS_MAX_WORDS])
{
	uint32_t w, n = 0;

	do {
		if (n == LM_EVENT_CHAOS_MAX_WORDS)
			return "a chaos line has more than 255 (decimal) words";
		if (!octal(c, 16, &w))
			return "a chaos line's words are not octal within 16 bits";
		words[n++] = (uint16_t)w;
	} while (c->p < c->end && *c->p++ == ' ');
	*ev = (lm_event_t){.count = ev->count, .kind = LM_EVENT_CHAOS,
	    .words = words, .nwords = n};
	return NULL;
}

/* One event line into *ev, a chaos event's words into words[]. */
static const char *
event(cursor_t *c, lm_event_t *ev, uint16_t words[LM_EVENT_CHAOS_MAX_WORDS])
{
	*ev = (lm_event_t){.kind = LM_EVENT_OTHER};
	if (!decimal(c, &ev->count) || c->p == c->end || *c->p++ != ' ')
		return "an event line does not start with a decimal count";
	if (word(c, "key"))
		return key(c, ev);
	if (word(c, "type")) {
		ev->what = "a replayed type event is due, and no key table "
		    "translates text to codes (S3.4)";
		return NULL;
	}
	if (word(c, "chaos"))
		return chaos(c, ev, words);
	return "an event line is not key, type or chaos";
}

static bool
printable(const char *p, const char *end)
{
	for (; p < end; p++)
		if (*p < ' ' || *p > '~')
			return false;
	return true;
}

/*
 * The line at *offset: its bounds into *c, *offset past it. False at the
 * end of the log.
 */
static bool
next_line(const lm_event_log_t *log, size_t *offset, cursor_t *c)
{
	const char *p = (const char *)log->bytes + *offset;
	const char *end = (const char *)log->bytes + log->size;
	const char *nl;

	if (p >= end)
		return false;
	nl = memchr(p, '\n', (size_t)(end - p));
	*c = (cursor_t){p, nl != NULL ? nl : end};
	*offset = (size_t)((nl != NULL ? nl + 1 : end) -
	    (const char *)log->bytes);
	return true;
}

static bool
comment(const cursor_t *c)
{
	return c->p < c->end && *c->p == '#';
}

/*
 * The source (events.h): event number `index`, found by walking the
 * checked log from the cursor, which a lower index sends back to the
 * start. A run asks for each index in turn, so the walk is linear, and
 * for the same index at each boundary until it is delivered, which the
 * kept event answers.
 */
static bool
next_event(void *ctx, uint64_t index, lm_event_t *ev)
{
	lm_event_log_t *log = ctx;
	size_t offset;
	cursor_t c;

	if (index >= log->events)
		return false;
	if (log->has_current && log->at == index) {
		*ev = log->current;
		return true;
	}
	if (index < log->at)
		log->at = log->offset = 0;
	for (;;) {
		offset = log->offset;
		if (!next_line(log, &offset, &c))
			return false;
		if (!comment(&c)) {
			if (log->at == index) {
				log->has_current = event(&c, &log->current,
				    log->words) == NULL;
				*ev = log->current;
				return log->has_current;
			}
			log->at++;
			log->has_current = false;
		}
		log->offset = offset;
	}
}

const char *
lm_event_log_parse(const uint8_t *bytes, size_t size, lm_event_log_t *log,
    uint64_t *lineno)
{
	size_t offset = 0;
	uint64_t last = 0;
	cursor_t c;

	*log = (lm_event_log_t){.bytes = bytes, .size = size,
	    .source = {.next = next_event, .ctx = log}};
	*lineno = 0;
	if (size > LM_EVENTS_MAX_BYTES)
		return "the log is larger than 64 MB";
	while (next_line(log, &offset, &c)) {
		lm_event_t ev;
		uint16_t words[LM_EVENT_CHAOS_MAX_WORDS];
		const char *rule;

		++*lineno;
		if ((size_t)(c.end - c.p) > LM_EVENTS_LINE_MAX)
			return "a line is longer than 4096 bytes";
		if (!printable(c.p, c.end))
			return "a line holds a byte that is not printable ASCII";
		if (comment(&c)) {
			static const char prefix[] = "# usim adapter events ";
			size_t n = (size_t)(c.end - c.p);

			if (*lineno == 1 && n >= sizeof prefix - 1 &&
			    memcmp(c.p, prefix, sizeof prefix - 1) == 0 &&
			    (n != sizeof LM_EVENTS_HEADER - 1 ||
			    memcmp(c.p, LM_EVENTS_HEADER, n) != 0))
				return "the header is not this version's";
			continue;
		}
		if ((rule = event(&c, &ev, words)) != NULL)
			return rule;
		if (log->events > 0 && ev.count < last)
			return "a count decreases";
		last = ev.count;
		log->events++;
	}
	return NULL;
}

/* The rule the log's event ev breaks as a logged keyboard word, or NULL. */
static const char *
keyboard_rule(const lm_event_t *ev)
{
	switch (ev->kind) {
	case LM_EVENT_KEY:
		return ev->code == LM_CADR_BOOT_WORD_COLD ||
		    ev->code == LM_CADR_BOOT_WORD_WARM
		    ? "a boot word is not replayed" : NULL;
	case LM_EVENT_CHAOS:
		return "a chaos event: the run loop delivers keyboard words "
		    "only";
	case LM_EVENT_OTHER:
		return "a key name or type text: only a recorded `key CODE` "
		    "is replayed";
	}
	return "an event of no known kind";
}

const char *
lm_event_log_keys(lm_event_log_t *log, lm_cadr_event_t **events, size_t *count,
    uint64_t *index)
{
	lm_cadr_event_t *out = NULL;

	*events = NULL;
	*count = 0;
	*index = 0;
	if (log->events > 0 &&
	    (out = calloc((size_t)log->events, sizeof out[0])) == NULL)
		return "out of memory";
	for (uint64_t i = 0; i < log->events; i++) {
		lm_event_t ev;
		const char *rule;

		*index = i;
		rule = log->source.next(log->source.ctx, i, &ev)
		    ? keyboard_rule(&ev) : "the event cannot be read";
		if (rule != NULL) {
			free(out);
			return rule;
		}
		out[i] = (lm_cadr_event_t){.count = ev.count, .word = ev.code};
	}
	*events = out;
	*count = (size_t)log->events;
	return NULL;
}
