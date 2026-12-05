/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The measurement file of lm boot --measure (docs/lockstep.md 2). */

#include <inttypes.h>

#include "measure.h"

/* One KIND record for each counted address of one space, in address order. */
static bool
write_space(FILE *out, const char *kind, const char *space, const uint64_t count[LM_CADR_CONTROL_STORE_WORDS])
{
	bool ok = true;

	for (uint32_t address = 0; ok && address < LM_CADR_CONTROL_STORE_WORDS; address++)
		if (count[address] != 0)
			ok = fprintf(out, "%s %s %05" PRIo32 " %" PRIu64 "\n", kind, space, address, count[address]) > 0;
	return ok;
}

bool
lm_measure_write(FILE *out, const lm_measure_t *measure)
{
	bool ok = fprintf(out, "# lm-measure 3\nsteps %" PRIu64 " %" PRIu64 "\nh18 %" PRIu64 "\n", measure->from,
	                  measure->to, measure->h18) > 0;

	ok = ok && write_space(out, "h18", "prom", measure->h18_by_address->prom);
	ok = ok && write_space(out, "h18", "control", measure->h18_by_address->control);
	ok = ok && write_space(out, "h13", "prom", measure->steps_by_address->prom);
	ok = ok && write_space(out, "h13", "control", measure->steps_by_address->control);
	/* Slot i is address LM_CADR_ADDR_XBUS_IO_FIRST + i, so slot order is address order. */
	for (uint32_t i = 0; ok && i < LM_CADR_BUS_HISTOGRAM_SLOTS; i++) {
		const lm_cadr_bus_count_t *count = &measure->histogram->slot[i];

		if (count->reads != 0 || count->writes != 0)
			ok = fprintf(out, "h19 %08" PRIo32 " %" PRIu64 " %" PRIu64 "\n",
			             (uint32_t)(LM_CADR_ADDR_XBUS_IO_FIRST + i), count->reads, count->writes) > 0;
	}
	ok = ok && fputs("end\n", out) >= 0;
	/* fclose reports a write that buffering delayed. */
	return fclose(out) == 0 && ok;
}
