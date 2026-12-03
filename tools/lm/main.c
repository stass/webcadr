/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The lm command line tool. */

#include <stdio.h>
#include <string.h>

#include "lm/core.h"

static int
usage(void)
{
	fputs("usage: lm --version\n", stderr);
	return 2;
}

int
main(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts(lm_version());
		return 0;
	}
	return usage();
}
