/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The seeded run of the cut-at-every-step harness (make check-seeded;
 * docs/state-contract.md 7, Resume after any step): built with
 * LM_STATE_SEEDED, the writer leaves MD out of the CPU record, and the
 * harness runs the first STEPS steps after power-on on the PROM image
 * and a small disk (tests/unit/small_disk.h). It exits 0 when the harness
 * still agrees, which means the seed was not caught, 1 when it finds the
 * difference, as it must, and 2 when it cannot run.
 *
 *   cut-seeded PROM STEPS
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "lm/state_image.h"
#include "../../tools/lm/cut.h"
#include "../unit/small_disk.h"

int
main(int argc, char **argv)
{
	char path[1024], error[256];
	lm_micro_machine_t *vm;
	lm_cut_result_t result;
	uint64_t checked = 0;

	if (argc != 3 || !lm_test_small_disk(path, sizeof path)) {
		fprintf(stderr, "usage: cut-seeded PROM STEPS\n");
		return 2;
	}
	vm = lm_micro_machine_power_on(argv[1], path, NULL, error, sizeof error);
	unlink(path);
	if (vm == NULL) {
		fprintf(stderr, "cut-seeded: %s\n", error);
		return 2;
	}
	lm_state_seed_drop_md = true;
	result = lm_cut_check(vm, strtoull(argv[2], NULL, 10), &checked, error, sizeof error);
	lm_micro_machine_free(vm);
	if (result == LM_CUT_ERROR) {
		fprintf(stderr, "cut-seeded: %s\n", error);
		return 2;
	}
	printf("cut-seeded: %s at step %llu\n", result == LM_CUT_DIFFER ? "caught" : "not caught",
	       (unsigned long long)checked);
	return result == LM_CUT_DIFFER ? 1 : 0;
}
