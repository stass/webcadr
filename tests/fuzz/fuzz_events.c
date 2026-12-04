/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the event log reader (tools/lm/events.h,
 * docs/lockstep.md 2): the input is checked as a whole log, and the
 * source it yields is asked for its first event.
 */

#include <stddef.h>
#include <stdint.h>

#include "events.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static lm_event_log_t log;
	uint64_t lineno;
	lm_event_t ev;

	if (lm_event_log_parse(data, size, &log, &lineno) == NULL)
		for (uint64_t i = 0; i < log.events && i < 64u; i++)
			(void)log.source.next(log.source.ctx, i, &ev);
	return 0;
}
