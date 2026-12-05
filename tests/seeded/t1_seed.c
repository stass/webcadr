/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The seed in force in a binary built with LM_T1_SEEDED (include/lm/
 * t1_seed.h, make check-seeded): the one LM_T1_SEED names in the
 * environment, selected before main runs, or none without it. An unknown
 * name exits 2, so a misspelt seed never runs as the unseeded build.
 * LM_T1_SEED=list prints each seed and its test, one per line, and exits
 * 0: tests/seeded/t1-seeded takes the table from the binary it runs.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/t1_seed.h"

lm_t1_seed_t lm_t1_seed = LM_T1_SEED_NONE;

static const char *const names[] = {
	"NONE",
#define LM_T1_SEED_NAME(name, test) #name,
	LM_T1_SEEDS(LM_T1_SEED_NAME)
#undef LM_T1_SEED_NAME
};

static const char *const tests[] = {
#define LM_T1_SEED_TEST(name, test) #test,
	LM_T1_SEEDS(LM_T1_SEED_TEST)
#undef LM_T1_SEED_TEST
};

_Static_assert(sizeof names / sizeof names[0] == LM_T1_SEED_COUNT, "a name for every seed");

__attribute__((constructor)) static void
select_seed(void)
{
	const char *wanted = getenv("LM_T1_SEED");

	if (wanted == NULL)
		return;
	if (strcmp(wanted, "list") == 0) {
		for (int i = 1; i < LM_T1_SEED_COUNT; i++)
			printf("%s %s\n", names[i], tests[i - 1]);
		exit(0);
	}
	for (int i = 0; i < LM_T1_SEED_COUNT; i++)
		if (strcmp(names[i], wanted) == 0) {
			lm_t1_seed = (lm_t1_seed_t)i;
			return;
		}
	fprintf(stderr, "LM_T1_SEED: no seed named %s\n", wanted);
	exit(2);
}
