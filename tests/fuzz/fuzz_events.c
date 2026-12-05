/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the event log reader (lm/events.h,
 * docs/lockstep.md 2): the input is checked as a whole log, the source it
 * yields is asked for its first events, and a log of at most 64 events is
 * turned into the run loop's events. Each must be within its device's
 * ranges, and the packets' words must follow one another in the word
 * array in log order. Dictionary tests/fuzz/events.dict.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/events.h"

#define MAX_EVENTS 64u
#define MAX_WORDS (MAX_EVENTS * LM_EVENT_CHAOS_MAX_WORDS)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/*
 * Whether the run loop's event e is one its device takes (lm_cadr_run_t);
 * a packet's words must start at *next, which moves past them.
 */
static int
in_range(const lm_cadr_event_t *e, const uint32_t **next)
{
	switch (e->kind) {
	case LM_CADR_EVENT_KEY:
		return e->word <= 077777777u;
	case LM_CADR_EVENT_MOUSE:
		return e->dx >= -2048 && e->dx <= 2047 && e->dy >= -2048 &&
		    e->dy <= 2047 && e->switches <= 7u;
	case LM_CADR_EVENT_CHAOS:
		if (e->words != *next || e->nwords < 1 ||
		    e->nwords > LM_EVENT_CHAOS_MAX_WORDS)
			return 0;
		for (uint32_t i = 0; i < e->nwords; i++)
			if (e->words[i] > 0177777u)
				return 0;
		*next += e->nwords;
		return 1;
	}
	return 0;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static lm_event_log_t log;
	static lm_cadr_event_t events[MAX_EVENTS];
	static uint32_t words[MAX_WORDS];
	const uint32_t *next = words;
	uint64_t lineno, index;
	lm_event_t ev;

	if (lm_event_log_parse(data, size, &log, &lineno) != NULL)
		return 0;
	for (uint64_t i = 0; i < log.events && i < MAX_EVENTS; i++)
		(void)log.source.next(log.source.ctx, i, &ev);
	/* 64 events of at most 255 words each fit in words. */
	if (log.events > MAX_EVENTS ||
	    lm_event_log_run_events(&log, events, words, &index) != NULL)
		return 0;
	for (uint64_t i = 0; i < log.events; i++)
		if (!in_range(&events[i], &next))
			__builtin_trap();
	if (next != words + log.chaos_words)
		__builtin_trap();
	return 0;
}
