/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include <string.h>

#include "lm/core.h"
#include "lm_test.h"

LM_TEST(selftest_passes)
{
	LM_CHECK(lm_selftest() == 0);
}

LM_TEST(version_line_starts_with_the_tool_name)
{
	LM_CHECK(strncmp(lm_version(), "lm ", 3) == 0);
}
