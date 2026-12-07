/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The core's version line and build self-test. */

#include <stddef.h>

#include "lm/core.h"
#include "profile_id.h"

#define LM_VERSION "0.1.0"

static const char version_line[] =
    "lm " LM_VERSION " (profile " LM_PROFILE_NAME ", " LM_PROFILE_ARCHIVE
    " sha256 " LM_PROFILE_ARCHIVE_SHA256 ")";

const char *
lm_version(void)
{
	return version_line;
}

static int
is_lower_hex(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

int
lm_selftest(void)
{
	static const char digest[] = LM_PROFILE_ARCHIVE_SHA256;

	if (sizeof(digest) != 64 + 1)
		return 1;
	for (size_t i = 0; i < 64; i++) {
		if (!is_lower_hex(digest[i]))
			return 2;
	}
	return 0;
}
