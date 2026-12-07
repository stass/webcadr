/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The cut-at-every-step harness (docs/state-contract.md 7, Resume after
 * any step): a machine's run is cut at every step of a window, saved and
 * loaded again, and the continued run must leave the same state as the
 * uncut one, step for step.
 */

#ifndef LM_TOOL_CUT_H
#define LM_TOOL_CUT_H

#include <stddef.h>
#include <stdint.h>

#include "cli.h"
#include "micro_machine.h"

typedef enum lm_cut_result {
	LM_CUT_SAME,    /* every step of the window agreed */
	LM_CUT_DIFFER,  /* a step after a cut left another state or stop */
	LM_CUT_ERROR    /* a save or load failed; error says which */
} lm_cut_result_t;

/*
 * Runs vm `steps` steps from where it stands, saving its image after each
 * step (the uncut run), then loads its starting image again and runs the
 * same window cut at every step: before each step it saves the image,
 * empties the disk overlay, loads the image and steps, and the image after
 * the step must equal the uncut run's at that step, byte for byte, with
 * the same stop report, every field of it, and step count. A stop that
 * refuses the save (FAULT, UNIMPLEMENTED) ends the window; the cut run
 * must stop there with the same report and step count. At zero steps the
 * harness checks that the starting image loads and saves again unchanged.
 * *checked is the steps compared; on LM_CUT_DIFFER the step that differed
 * (from 0, the window's first) is *checked. vm has no Chaosnet peer: each
 * load puts the log's position at the image's events_delivered, the
 * position only a run without the peer leaves (docs/chaosnet-peer.md 3.1).
 */
lm_cut_result_t lm_cut_check(lm_micro_machine_t *vm, uint64_t steps, uint64_t *checked, char *error,
                             size_t size);

/* The options of lm dev cut, named by main.c's row. */
typedef enum lm_cut_option {
	LM_CUT_OPT_STEPS,
	LM_CUT_OPT_START,
	LM_CUT_OPT_EVENTS,
	LM_CUT_OPT_LOAD_STATE,
} lm_cut_option_t;

/* lm cut [--start N] --steps N [--events LOG] [--load-state IN] PROM DISK */
int lm_cut_main(const lm_cli_args_t *args);

#endif
