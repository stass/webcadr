/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_MEASURE_H
#define LM_TOOL_MEASURE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/cadr.h"
#include "lm/cadr_memory.h"

/*
 * What lm dev boot --measure collects over a run (engine 4.5 H18 and H19,
 * H13 and H14): the run's first and last step counts, counted from power-on,
 * the H18 count, the same count by executing address, the steps by
 * executing address, the H14 counts, and the bus histogram over the
 * steps between them.
 */
typedef struct lm_measure {
	uint64_t from;
	uint64_t to;
	uint64_t h18;
	const lm_cadr_address_counts_t *h18_by_address;
	const lm_cadr_address_counts_t *steps_by_address;
	const lm_cadr_h14_t *h14;
	const lm_cadr_bus_histogram_t *histogram;
} lm_measure_t;

/*
 * Writes the measurement file (docs/lockstep.md 2, The measurement file)
 * to out, a file lm_create_private() created: the header, the steps and
 * total h18 records, one h18 record for each counted PROM address, then
 * for each counted control-store address, the same h13 records for the
 * steps by address, the h14 records, one h19 record for each bus address the histogram
 * counted, each group in increasing address order, and the end record,
 * whose absence marks a file cut short. measure->h18_by_address,
 * measure->steps_by_address, measure->h14 and measure->histogram are not
 * NULL. out is
 * closed in every case. False when a write or the close fails.
 */
bool lm_measure_write(FILE *out, const lm_measure_t *measure);

#endif
