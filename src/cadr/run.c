/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T0 between steps: power-on (docs/machine-contract.md 12.5), reset and
 * the boot signal (12.2, 12.3), and the run loop with its stop record
 * (2.3, 12.4; docs/microcode-engine.md 9.3, 10).
 *
 * The stop record is the one place a terminal stop (UNIMPLEMENTED, FAULT)
 * is kept: the run loop consults it before any step, and power-on, the
 * boot signal and the load of an image clear it. A halt needs no record:
 * the halt flag and OPC slot 0 are machine state. The report types have
 * no padding, so a plain copy copies every byte.
 */

#include "lm/cadr.h"
#include "lm/state_image.h"

/*
 * Reset (12.2): the halt flag 0, the page-fault flag 1, and the fetch
 * source's PROM-disable rule 2 (11.3). Nothing else changes.
 */
static void
reset(lm_cadr_t *m)
{
	m->halted = false;
	m->page_fault = true;
	lm_cadr_fetch_reset(m->fetch);
}

/* The processor's part of the boot signal (12.3), in its order. */
static void
raise_boot_signal(lm_cadr_t *m)
{
	reset(m);
	m->pending.unpc = 0;
	m->pending.inhibit = true;
	m->pending.oa = 0;
	m->stopped = (lm_cadr_stop_t){.status = LM_CADR_OK};
}

bool
lm_cadr_power_on(lm_cadr_t *m, lm_cadr_fetch_t *fetch, lm_cadr_measure_t *measure,
                 const uint64_t *prom, size_t count)
{
	if (count > LM_CADR_PROM_WORDS || (count > 0 && prom == NULL))
		return false;

	/* 1. Every element 0 but next_tick; the generation only grows. */
	lm_cadr_init(m, fetch);
	lm_cadr_fetch_power_on(fetch);
	m->counts.next_tick = LM_STATE_TICK_US;
	*measure = (lm_cadr_measure_t){.h18 = 0};

	/* 3. The PROM image; the size was checked above, so this succeeds. */
	(void)lm_cadr_fetch_load_prom(fetch, prom, count);

	/* 4. The boot signal, with no keyboard word. */
	raise_boot_signal(m);
	return true;
}

/* 12.3: the keyboard words of a cold and a warm boot (device contract 7.2). */
#define BOOT_WORD_COLD UINT32_C(077600046)
#define BOOT_WORD_WARM UINT32_C(077600062)

bool
lm_cadr_boot_signal(lm_cadr_t *m, lm_cadr_boot_t kind, uint32_t *keyboard_word)
{
	if ((kind != LM_CADR_BOOT_COLD && kind != LM_CADR_BOOT_WARM) ||
	    m->stopped.status == LM_CADR_FAULT)
		return false;
	raise_boot_signal(m);
	*keyboard_word = kind == LM_CADR_BOOT_COLD ? BOOT_WORD_COLD : BOOT_WORD_WARM;
	return true;
}

lm_cadr_status_t
lm_cadr_run(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus, uint64_t budget,
            lm_cadr_stop_t *stop)
{
	*stop = (lm_cadr_stop_t){.status = LM_CADR_OK};

	if (m->stopped.status != LM_CADR_OK) {
		*stop = m->stopped;
		return stop->status;
	}
	if (m->halted) {
		/* From machine state alone: OPC slot 0 holds the halting word's address. */
		*stop = (lm_cadr_stop_t){
		    .status = LM_CADR_HALT, .cause = LM_CADR_CAUSE_HALT, .upc = m->opc[0]};
		return LM_CADR_HALT;
	}

	for (uint64_t spent = 0; spent < budget; spent++) {
		lm_cadr_status_t status = lm_step(m, measure, bus, stop);

		if (status == LM_CADR_UNIMPLEMENTED || status == LM_CADR_FAULT)
			m->stopped = *stop;
		if (status != LM_CADR_OK)
			return status;
	}
	*stop = (lm_cadr_stop_t){.status = LM_CADR_BUDGET};
	return LM_CADR_BUDGET;
}
