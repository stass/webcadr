/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The unit-test runner. With no arguments it runs every test; otherwise it
 * runs the named tests in the order given. It prints one line per test and
 * exits 0 if all passed, 1 if any failed and 2 on an unknown test name.
 */

#include <stdio.h>
#include <string.h>

#include "lm_test.h"

/* registry.h is generated from tests/unit/test_*.c; see lm_test.h. */
#define LM_TEST_ENTRY(name) void lm_test_##name(void);
#include "registry.h"
#undef LM_TEST_ENTRY

typedef struct lm_test_case {
	const char *name;
	void (*run)(void);
} lm_test_case_t;

static const lm_test_case_t cases[] = {
#define LM_TEST_ENTRY(name) { #name, lm_test_##name },
#include "registry.h"
#undef LM_TEST_ENTRY
	{ NULL, NULL },
};

static bool current_failed;

void
lm_test_check(bool ok, const char *expr, const char *file, int line)
{
	if (ok)
		return;
	fprintf(stderr, "%s:%d: check failed: %s\n", file, line, expr);
	current_failed = true;
}

static const lm_test_case_t *
find_case(const char *name)
{
	for (const lm_test_case_t *c = cases; c->name != NULL; c++) {
		if (strcmp(c->name, name) == 0)
			return c;
	}
	return NULL;
}

/* Runs one test, prints its result line and returns whether it passed. */
static bool
run_case(const lm_test_case_t *c)
{
	current_failed = false;
	c->run();
	printf("%s %s\n", current_failed ? "FAIL" : "ok  ", c->name);
	return !current_failed;
}

int
main(int argc, char **argv)
{
	unsigned run = 0, failed = 0;

	/* Keep result lines in order with the check failures on stderr. */
	setvbuf(stdout, NULL, _IOLBF, 0);
	for (int i = 1; i < argc; i++) {
		if (find_case(argv[i]) == NULL) {
			fprintf(stderr, "lm-tests: no test named %s\n", argv[i]);
			return 2;
		}
	}
	if (argc > 1) {
		for (int i = 1; i < argc; i++, run++)
			failed += !run_case(find_case(argv[i]));
	} else {
		for (const lm_test_case_t *c = cases; c->name != NULL; c++, run++)
			failed += !run_case(c);
	}
	printf("%u tests, %u failed\n", run, failed);
	return failed == 0 ? 0 : 1;
}
