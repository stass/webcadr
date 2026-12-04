/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the event log reader (lm/events.h,
 * docs/lockstep.md 2): the input is checked as a whole log, the source it
 * yields is asked for its first events, and a log of at most 64 events is
 * turned into the run loop's events. Dictionary tests/fuzz/events.dict.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/events.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static lm_event_log_t log;
	static lm_cadr_event_t events[64];
	uint64_t lineno, index;
	lm_event_t ev;

	if (lm_event_log_parse(data, size, &log, &lineno) != NULL)
		return 0;
	for (uint64_t i = 0; i < log.events && i < 64u; i++)
		(void)log.source.next(log.source.ctx, i, &ev);
	if (log.events > 64u || lm_event_log_keys(&log, events, &index) != NULL)
		return 0;
	/* What the reader hands the run loop is within the board's ranges. */
	for (uint64_t i = 0; i < log.events; i++)
		if (events[i].kind == LM_CADR_EVENT_MOUSE &&
		    (events[i].dx < -2048 || events[i].dx > 2047 ||
		    events[i].dy < -2048 || events[i].dy > 2047 ||
		    events[i].switches > 7u))
			__builtin_trap();
	return 0;
}
