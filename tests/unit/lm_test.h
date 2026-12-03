/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The unit-test runner's interface. A test is a function defined with
 * LM_TEST(name) at the start of a line in tests/unit/test_*.c. The build
 * collects every such line into the runner's table (tests/unit/registry.awk),
 * so defining a test is all it takes to run it. LM_CHECK records a failure
 * and lets the test continue.
 */

#ifndef LM_TEST_H
#define LM_TEST_H

#include <stdbool.h>

#define LM_TEST(name) \
	void lm_test_##name(void); \
	void lm_test_##name(void)

#define LM_CHECK(cond) lm_test_check((cond), #cond, __FILE__, __LINE__)

void lm_test_check(bool ok, const char *expr, const char *file, int line);

#endif
