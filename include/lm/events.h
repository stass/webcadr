/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_EVENTS_H
#define LM_EVENTS_H

/*
 * A replayed event log (docs/reference.md, Deterministic mode;
 * docs/lockstep.md 2), checked whole before a run and turned into the
 * run loop's logged events (lm_event_log_run_events).
 *
 * The source yields each event in turn: `key CODE` as a key event with
 * its code, which the keyboard delivers (docs/device-contract.md 7.2);
 * `chaos W...` as a chaos event with its 1 to 255 (decimal) words, which
 * the Chaosnet interface takes (9.2); `mouse DX DY B` as a mouse event
 * with its counts and switches, which the I/O board takes (7.3); `key
 * NAME` and `type TEXT` as events no device takes, so the first of them
 * that becomes due stops the run.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"

/*
 * A replayed event (docs/lockstep.md 2): the boundary count it is due at
 * and what it is. A key event carries its key code for the keyboard
 * (docs/device-contract.md 7.2); a chaos event the receive buffer's 16-bit
 * words, 1 to LM_EVENT_CHAOS_MAX_WORDS of them, for the Chaosnet
 * interface (9.2), held by the source; a mouse event its counts and
 * switches for the I/O board (7.3); any other event, which no device
 * takes, carries in `what` a static sentence saying so.
 */
#define LM_EVENT_CHAOS_MAX_WORDS 255u  /* decimal */

typedef enum lm_event_kind {
	LM_EVENT_KEY,
	LM_EVENT_CHAOS,
	LM_EVENT_MOUSE,
	LM_EVENT_OTHER
} lm_event_kind_t;

typedef struct lm_event {
	uint64_t count;
	lm_event_kind_t kind;
	uint32_t code;          /* LM_EVENT_KEY: the key code */
	const uint16_t *words;  /* LM_EVENT_CHAOS: the words, valid until the
	                           source's next call */
	uint32_t nwords;        /* LM_EVENT_CHAOS: how many */
	int32_t dx, dy;         /* LM_EVENT_MOUSE: the counts, -2048 to 2047
	                           (decimal) */
	uint32_t switches;      /* LM_EVENT_MOUSE: the switches, 0 to 7 */
	const char *what;       /* LM_EVENT_OTHER: why it cannot be delivered */
} lm_event_t;

/*
 * An event source: a reader of a replayed event log. next fills *event
 * with the log's event number `index` (from 0) and returns true, or
 * returns false when the log has no such event; next changes nothing
 * the machine can see.
 */
typedef struct lm_events {
	bool (*next)(void *ctx, uint64_t index, lm_event_t *event);
	void *ctx;
} lm_events_t;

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
 * the same event again parses its line once.
 */
typedef struct lm_event_log {
	const uint8_t *bytes;
	size_t size;
	uint64_t events;     /* events in the log */
	uint64_t chaos_words; /* the words of its chaos events, together */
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

/*
 * The checked log's events as the run loop's logged keyboard words, mouse
 * events and packets (lm_cadr_run_t log), in order, into events, which
 * holds log->events entries (none for an empty log), with the packets'
 * words copied in order into words, which holds log->chaos_words (none
 * when that is 0). The caller owns both and keeps words while the events
 * are in use: each packet event points into it.
 *
 * Returns NULL, or the rule an event breaks; then *index holds that
 * event's number, from 0, and the entries before it are filled.
 *
 * Refused: a key given by name and type text, since the run loop delivers
 * keyboard codes only (a recording of the reference holds each typed key
 * as `key CODE`); and the boot words (device contract 7.2), which would
 * raise the boot signal inside a boundary's work, where the reference's
 * rule is not stated.
 *
 * The shortest event line is 8 bytes, so a 64 MB log makes at most about
 * 8.4 million events, 268 MB of events; a chaos line holds at most 255
 * words in 2 bytes each beyond its first, so at most about 33 million
 * words, 132 MB of words.
 */
const char *lm_event_log_run_events(lm_event_log_t *log,
    lm_cadr_event_t *events, uint32_t *words, uint64_t *index);

#endif
