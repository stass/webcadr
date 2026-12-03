/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_LOCKSTEP_MAIN_H
#define LM_TOOL_LOCKSTEP_MAIN_H

#include <stdio.h>

#include "lm/interp.h"

/*
 * `lm run`, `lm trace` and `lm compare` (docs/lockstep.md 5): one run loop
 * with three observers. Each takes the arguments after its command name
 * and returns the exit status: 0 the run reached M (and agreed), 1 an
 * engine result (a stop or a divergence), 2 refused input.
 */

int lm_run_main(int argc, char **argv);
int lm_trace_main(int argc, char **argv);
int lm_compare_main(int argc, char **argv);

/*
 * Prints vm->state.stop to `out`: the reason and what, the trap, the
 * instruction and its catalog row, the address, the funnel's and the
 * device's reports and the operands. `lm boot` prints its stop so too.
 */
void lm_print_stop(FILE *out, const lm_t *vm);

#endif
