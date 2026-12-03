/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The event log reader (events.h). The log is untrusted: its size and
 * line length are bounded, every byte is printable ASCII, and every line
 * is one of the four event forms with fields within their widths.
 * Provisional (docs/lockstep.md 9): key names and the words of one packet
 * are the event package's (plan S3.4); here any key name is accepted in
 * form.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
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

/* An octal token within `bits` bits, ending at a space or the line's end. */
static bool
octal(cursor_t *c, unsigned bits)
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
key(cursor_t *c)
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
	if (all_octal && c->end - c->p > 1 && !octal(c, 24))
		return "a key code is not within 24 bits";
	return NULL;
}

static const char *
chaos(cursor_t *c)
{
	do {
		if (!octal(c, 16))
			return "a chaos line's words are not octal within 16 bits";
	} while (c->p < c->end && *c->p++ == ' ');
	return NULL;
}

/* One event line: NULL or the rule broken; *what what it makes due. */
static const char *
event(cursor_t *c, uint64_t *count, const char **what)
{
	if (!decimal(c, count) || c->p == c->end || *c->p++ != ' ')
		return "an event line does not start with a decimal count";
	if (word(c, "key")) {
		*what = "a replayed key event is due and no keyboard device "
		    "takes it";
		return key(c);
	}
	if (word(c, "type")) {
		*what = "a replayed type event is due and no keyboard device "
		    "takes it";
		return NULL;
	}
	if (word(c, "chaos")) {
		*what = "a replayed chaos packet is due and no network device "
		    "takes it";
		return chaos(c);
	}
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

static bool
next_event(void *ctx, uint64_t *count, const char **what)
{
	const lm_event_log_t *log = ctx;

	if (!log->any)
		return false;
	*count = log->count;
	*what = log->what;
	return true;
}

const char *
lm_event_log_parse(const uint8_t *bytes, size_t size, lm_event_log_t *log,
    uint64_t *lineno)
{
	const char *p = (const char *)bytes, *end = p + size;
	uint64_t last = 0;

	*log = (lm_event_log_t){.source = {.next = next_event, .ctx = log}};
	*lineno = 0;
	if (size > LM_EVENTS_MAX_BYTES)
		return "the log is larger than 64 MB";
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *eol = nl != NULL ? nl : end;
		cursor_t c = {p, eol};
		uint64_t count;
		const char *what = NULL, *rule;

		++*lineno;
		if ((size_t)(eol - p) > LM_EVENTS_LINE_MAX)
			return "a line is longer than 4096 bytes";
		if (!printable(p, eol))
			return "a line holds a byte that is not printable ASCII";
		p = nl != NULL ? nl + 1 : end;
		if (c.p < c.end && *c.p == '#') {
			static const char prefix[] = "# usim adapter events ";
			size_t n = (size_t)(c.end - c.p);

			if (*lineno == 1 && n >= sizeof prefix - 1 &&
			    memcmp(c.p, prefix, sizeof prefix - 1) == 0 &&
			    (n != sizeof LM_EVENTS_HEADER - 1 ||
			    memcmp(c.p, LM_EVENTS_HEADER, n) != 0))
				return "the header is not this version's";
			continue;
		}
		if ((rule = event(&c, &count, &what)) != NULL)
			return rule;
		if (log->events > 0 && count < last)
			return "a count decreases";
		if (!log->any) {
			log->any = true;
			log->count = count;
			log->what = what;
		}
		last = count;
		log->events++;
	}
	return NULL;
}
