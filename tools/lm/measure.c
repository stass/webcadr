/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The measurement file of lm dev boot --measure (docs/lockstep.md 2). */

#include <inttypes.h>

#include "measure.h"

/*
 * One KIND record for each counted address of one space, in address
 * order, the address in `digits` octal digits: five for the control
 * store, four for dispatch memory.
 */
static bool
write_space(FILE *out, const char *kind, const char *space, const uint64_t *count, uint32_t words, int digits)
{
	bool ok = true;

	for (uint32_t address = 0; ok && address < words; address++)
		if (count[address] != 0)
			ok = fprintf(out, "%s %s %0*" PRIo32 " %" PRIu64 "\n", kind, space, digits, address, count[address]) > 0;
	return ok;
}

/* KIND's records for counts by control-store address, the PROM's first. */
static bool
write_address_counts(FILE *out, const char *kind, const lm_cadr_address_counts_t *counts)
{
	return write_space(out, kind, "prom", counts->prom, LM_CADR_CONTROL_STORE_WORDS, 5) &&
	       write_space(out, kind, "control", counts->control, LM_CADR_CONTROL_STORE_WORDS, 5);
}

/* The h14 records (docs/lockstep.md 2): the totals, the counts by address, then the write log. */
static bool
write_h14(FILE *out, const lm_cadr_h14_t *h14)
{
	uint64_t held = h14->after_load < LM_CADR_H14_LOG_ENTRIES ? h14->after_load : LM_CADR_H14_LOG_ENTRIES;
	bool ok = fprintf(out,
	                  "h14 executed %" PRIu64 "\nh14 oa-low %" PRIu64 "\nh14 oa-high %" PRIu64 "\nh14 after-load %" PRIu64 "\n",
	                  h14->executed, h14->oa_low, h14->oa_high, h14->after_load) > 0;

	ok = ok && write_address_counts(out, "h14 oa-write", &h14->oa_writes);
	ok = ok && write_address_counts(out, "h14 oa", &h14->oa_modified);
	ok = ok && write_address_counts(out, "h14 control-write", &h14->control_writes);
	ok = ok && write_space(out, "h14 dispatch-write", "prom", h14->dispatch_writes.prom,
	                       LM_CADR_DISPATCH_MEMORY_WORDS, 4);
	ok = ok && write_space(out, "h14 dispatch-write", "control", h14->dispatch_writes.control,
	                       LM_CADR_DISPATCH_MEMORY_WORDS, 4);
	for (uint64_t i = 0; ok && i < held; i++) {
		const lm_cadr_h14_write_t *write = &h14->log[i];
		bool control = write->memory == LM_CADR_H14_CONTROL_STORE;

		ok = fprintf(out, "h14 write %" PRIu64 " %s %0*" PRIo32 " %05" PRIo32 "\n", write->step,
		             control ? "control" : "dispatch", control ? 5 : 4, write->address, write->pc) > 0;
	}
	return ok;
}

bool
lm_measure_write(FILE *out, const lm_measure_t *measure)
{
	bool ok = fprintf(out, "# lm-measure 4\nsteps %" PRIu64 " %" PRIu64 "\nh18 %" PRIu64 "\n", measure->from,
	                  measure->to, measure->h18) > 0;

	ok = ok && write_address_counts(out, "h18", measure->h18_by_address);
	ok = ok && write_address_counts(out, "h13", measure->steps_by_address);
	ok = ok && write_h14(out, measure->h14);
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
