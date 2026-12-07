/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_COMPILE_H
#define LM_TOOL_COMPILE_H

/* lm compile: T1's module for a control store (docs/design-ucode-compiler.md 6.5). */
#include "cli.h"

/* The options of lm dev compile, named by main.c's row. */
typedef enum lm_compile_option {
	LM_COMPILE_OPT_PROM,
	LM_COMPILE_OPT_DISK,
	LM_COMPILE_OPT_CONTROL_STORE,
	LM_COMPILE_OPT_OUT,
	LM_COMPILE_OPT_CAPACITY,
	LM_COMPILE_OPT_REPORT,
	LM_COMPILE_OPT_NO_INLINE_FORMS,
} lm_compile_option_t;

int lm_compile_main(const lm_cli_args_t *args);

#endif /* LM_TOOL_COMPILE_H */
