/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_MICRO_H
#define LM_TOOL_MICRO_H

/*
 * lm micro-record [--start N] --steps N [--digest K] PROM DISK OUT
 *   Powers T0 on with the PROM and disk images and writes its micro
 *   record (docs/micro-record.md) of the window of N steps from START
 *   (default 0) to OUT, which must not exist; D lines every K steps when
 *   K is given. 0 when the window is complete, 1 when T0 stopped first
 *   (the stop is reported on stderr), 2 on a usage error or refusal.
 *
 * lm micro-compare [--start N] REFERENCE T0
 *   Compares the reference's record with T0's and reports the first
 *   divergence (micro_record.h); START is the window's first step. 0 when
 *   the records are the same, 1 when they differ or one is incomplete, 2
 *   when a record is refused.
 */

int lm_micro_record_main(int argc, char **argv);
int lm_micro_compare_main(int argc, char **argv);

#endif
