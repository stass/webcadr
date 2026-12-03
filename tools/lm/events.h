/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_EVENTS_H
#define LM_TOOL_EVENTS_H

/*
 * A replayed event log (docs/reference.md, Deterministic mode;
 * docs/lockstep.md 4 and 9), checked whole before a run and offered to
 * the interpreter as its event source (lm_events_t).
 *
 * The source yields each event in turn: `key CODE` as a key event with
 * its code, which the keyboard delivers (docs/device-contract.md 3.2);
 * `chaos W...` as a chaos event with its 1 to 255 (decimal) words, which
 * the Chaosnet interface takes (13.6); `key NAME` and `type TEXT` as
 * events no device takes, so the first of them that becomes due stops
 * the run.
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

/*
 * A checked log. The source reads the log's bytes, which the log borrows,
 * walking them with a cursor: event number `at` starts at byte `offset`.
 * It keeps the last event it yielded, number `at`, in `current` (when
 * `has_current`), with a chaos event's words in `words`, so asking for
 * the same event at each boundary while it waits parses its line once.
 */
typedef struct lm_event_log {
	const uint8_t *bytes;
	size_t size;
	uint64_t events;     /* events in the log */
	uint64_t at;
	size_t offset;
	bool has_current;
	lm_event_t current;
	uint16_t words[LM_EVENT_CHAOS_MAX_WORDS];
	lm_events_t source;  /* yields the events; ctx is this log */
} lm_event_log_t;

/*
 * Checks the `size` bytes of a log and fills *log. Returns NULL, or the
 * rule broken with its line number in *lineno. Neither the bytes nor *log
 * may move or be freed after this call while the source is in use.
 */
const char *lm_event_log_parse(const uint8_t *bytes, size_t size,
    lm_event_log_t *log, uint64_t *lineno);

#endif
