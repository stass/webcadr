/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the lockstep trace reader (tools/lm/lockstep.h,
 * docs/lockstep.md 9): the input is read as a whole trace, line by line,
 * to its end or its first refusal.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "lockstep.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	FILE *f;
	lm_trace_reader_t r = {.path = "fuzz"};
	lm_trace_line_t line;
	const char *rule;

	if (size == 0 || (f = fmemopen((void *)(uintptr_t)data, size, "r")) ==
	    NULL)
		return 0;
	r.f = f;
	while (lm_trace_next(&r, &line, &rule) == LM_TRACE_LINE)
		continue;
	fclose(f);
	return 0;
}
