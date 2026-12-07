/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_TRACE_H
#define LM_TOOL_TRACE_H

/* lm trace and lm trace-compare; trace.c describes them. */
#include "cli.h"

/* The options of lm dev trace, named by main.c's row. */
typedef enum lm_trace_option {
	LM_TRACE_OPT_COUNT,
	LM_TRACE_OPT_FULL,
	LM_TRACE_OPT_INTERVAL,
	LM_TRACE_OPT_EVENTS,
} lm_trace_option_t;

int lm_trace_main(const lm_cli_args_t *args);
int lm_trace_compare_main(const lm_cli_args_t *args);

#endif
