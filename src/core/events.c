/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The event log reader (lm/events.h). The log is untrusted: its size and
 * line length are bounded, every byte is printable ASCII, and every line
 * is one of the five event forms with fields within their widths.
 * Provisional (docs/lockstep.md 2): key names and the words of one packet
 * are the event package's (plan S3.4); here any key name is accepted in
 * form, and only a key given by its code can be delivered. A chaos line
 * holds 1 to 255 (decimal) words of 16 bits, the most the microcode reads
 * of one packet (docs/device-contract.md 9.2), so the interface takes
 * every packet the reader hands the run loop.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/events.h"

/* Whether the n bytes at a and b are the same (the core has no C library). */
static bool
same_bytes(const char *a, const char *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (a[i] != b[i])
			return false;
	}
	return true;
}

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
	size_t n = 0;

	while (w[n] != '\0')
		n++;
	if ((size_t)(c->end - c->p) <= n || !same_bytes(c->p, w, n) ||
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

/*
 * A mouse count (docs/device-contract.md 7.3): `0|-?[1-9][0-9]*` within
 * -2048 to 2047 (decimal), ending at a space or the line's end.
 */
static bool
mouse_count(cursor_t *c, int32_t *out)
{
	bool negative = c->p < c->end && *c->p == '-';
	cursor_t d = {c->p + (negative ? 1 : 0), c->end};
	uint64_t v;

	if (!decimal(&d, &v) || (d.p < d.end && *d.p != ' ') ||
	    (negative && v == 0) || v > (negative ? 2048u : 2047u))
		return false;
	c->p = d.p;
	*out = negative ? -(int32_t)v : (int32_t)v;
	return true;
}

/* `mouse DX DY B`: two counts and one digit 0 to 7, single spaces. */
static const char *
mouse(cursor_t *c, lm_event_t *ev)
{
	if (!mouse_count(c, &ev->dx) || c->p == c->end || *c->p++ != ' ' ||
	    !mouse_count(c, &ev->dy))
		return "a mouse line's counts are not decimal within -2048 to "
		    "2047";
	if (c->p == c->end || *c->p++ != ' ')
		return "a mouse line has no switches";
	if (c->end - c->p != 1 || *c->p < '0' || *c->p > '7')
		return "a mouse line's switches are not one digit 0 to 7";
	ev->switches = (uint32_t)(*c->p - '0');
	ev->kind = LM_EVENT_MOUSE;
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
	if (word(c, "mouse"))
		return mouse(c, ev);
	return "an event line is not key, type, chaos or mouse";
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
	const char *nl = p;

	if (p >= end)
		return false;
	while (nl < end && *nl != '\n')
		nl++;
	if (nl == end)
		nl = NULL;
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
			    same_bytes(c.p, prefix, sizeof prefix - 1) &&
			    (n != sizeof LM_EVENTS_HEADER - 1 ||
			    !same_bytes(c.p, LM_EVENTS_HEADER, n)))
				return "the header is not this version's";
			continue;
		}
		if ((rule = event(&c, &ev, words)) != NULL)
			return rule;
		if (log->events > 0 && ev.count < last)
			return "a count decreases";
		last = ev.count;
		log->events++;
		if (ev.kind == LM_EVENT_CHAOS)
			log->chaos_words += ev.nwords;
	}
	return NULL;
}

/* Where the next packet's words go in the caller's array, and how many it has left. */
typedef struct word_cursor {
	uint32_t *next;
	uint64_t left;
} word_cursor_t;

/*
 * The log's event ev as the run loop's event into *out, or the rule it
 * breaks. A chaos event's words are copied to the cursor, which moves
 * past them.
 */
static const char *
run_event(const lm_event_t *ev, lm_cadr_event_t *out, word_cursor_t *w)
{
	switch (ev->kind) {
	case LM_EVENT_KEY:
		if (ev->code == LM_CADR_BOOT_WORD_COLD ||
		    ev->code == LM_CADR_BOOT_WORD_WARM)
			return "a boot word is not replayed";
		*out = (lm_cadr_event_t){.count = ev->count,
		    .kind = LM_CADR_EVENT_KEY, .word = ev->code};
		return NULL;
	case LM_EVENT_MOUSE:
		*out = (lm_cadr_event_t){.count = ev->count,
		    .kind = LM_CADR_EVENT_MOUSE, .dx = (int16_t)ev->dx,
		    .dy = (int16_t)ev->dy, .switches = (uint8_t)ev->switches};
		return NULL;
	case LM_EVENT_CHAOS:
		if (ev->nwords < 1 || ev->nwords > LM_EVENT_CHAOS_MAX_WORDS)
			return "a packet is not 1 to 255 (decimal) words";
		if (ev->nwords > w->left)
			return "the log's packets hold more words than its parse "
			    "counted";
		for (uint32_t i = 0; i < ev->nwords; i++)
			w->next[i] = ev->words[i];
		*out = (lm_cadr_event_t){.count = ev->count,
		    .kind = LM_CADR_EVENT_CHAOS, .nwords = (uint16_t)ev->nwords,
		    .words = w->next};
		w->next += ev->nwords;
		w->left -= ev->nwords;
		return NULL;
	case LM_EVENT_OTHER:
		return "a key name or type text: only a recorded `key CODE` "
		    "is replayed";
	}
	return "an event of no known kind";
}

const char *
lm_event_log_run_events(lm_event_log_t *log, lm_cadr_event_t *events,
    uint32_t *words, uint64_t *index)
{
	word_cursor_t w = {.next = words, .left = log->chaos_words};

	*index = 0;
	for (uint64_t i = 0; i < log->events; i++) {
		lm_event_t ev;
		const char *rule;

		*index = i;
		rule = log->source.next(log->source.ctx, i, &ev)
		    ? run_event(&ev, &events[i], &w)
		    : "the event cannot be read";
		if (rule != NULL)
			return rule;
	}
	return NULL;
}
