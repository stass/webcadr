/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_EVENTS_H
#define LM_TOOL_EVENTS_H

/*
 * A replayed event log (docs/reference.md, Deterministic mode;
 * docs/lockstep.md 4 and 9), checked whole before a run and offered to
 * the interpreter as its event source (lm_events_t).
 *
 * No device model takes an event yet, so the first event that becomes due
 * stops the run and no event is ever delivered: the source keeps only the
 * first event, and the rest of the log is checked in form and dropped.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/interp.h"

/* The bounds of section 9. */
#define LM_EVENTS_MAX_BYTES (64u * 1024u * 1024u)
#define LM_EVENTS_LINE_MAX 4096u

/* The header a recorded log starts with; a hand-written one may omit it. */
#define LM_EVENTS_HEADER "# usim adapter events 2: virtual time 1 us per " \
	"macroinstruction and per clock read, 60 Hz tick every 16667 us"

typedef struct lm_event_log {
	bool any;            /* the log holds an event */
	uint64_t count;      /* the first event's count */
	const char *what;    /* what is due at it, a static string */
	uint64_t events;     /* events in the log */
	lm_events_t source;  /* yields the first event; ctx is this log */
} lm_event_log_t;

/*
 * Checks the `size` bytes of a log and fills *log. Returns NULL, or the
 * rule broken with its line number in *lineno. *log must not move after
 * this call while the source is in use.
 */
const char *lm_event_log_parse(const uint8_t *bytes, size_t size,
    lm_event_log_t *log, uint64_t *lineno);

#endif
